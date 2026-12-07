#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>

#include "printer.h"
#include <math.h>

static NSString *driverText(const char *text)
{
    if (!text)
        return @"";
    return [NSString stringWithUTF8String:text] ?:
           [[NSString alloc] initWithCString:text encoding:NSISOLatin1StringEncoding] ?: @"";
}

static NSTextField *label(NSString *text, CGFloat size, NSFontWeight weight)
{
    NSTextField *field = [NSTextField labelWithString:text];
    field.font = [NSFont systemFontOfSize:size weight:weight];
    return field;
}

static NSStackView *stack(NSArray<NSView *> *views, NSUserInterfaceLayoutOrientation orientation,
                          CGFloat spacing)
{
    NSStackView *view = [NSStackView stackViewWithViews:views];
    view.orientation = orientation;
    view.distribution = NSStackViewDistributionFill;
    view.alignment = orientation == NSUserInterfaceLayoutOrientationVertical ?
        NSLayoutAttributeLeading : NSLayoutAttributeCenterY;
    view.spacing = spacing;
    return view;
}

@interface PPPreview : NSView
@property (strong) NSImage *image;
@property PPLayout targetLayout;
@property BOOL showTarget;
@end

@implementation PPPreview
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    [[NSColor controlBackgroundColor] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:10 yRadius:10] fill];
    PPLayout layout = self.targetLayout;
    if (layout.width <= 0 || layout.height <= 0)
        return;
    CGFloat scale = MIN((NSWidth(self.bounds) - 58) / layout.width,
                        (NSHeight(self.bounds) - 52) / layout.height);
    if (scale <= 0)
        return;

    NSRect sheet = NSMakeRect((NSWidth(self.bounds) - layout.width * scale) / 2,
                              (NSHeight(self.bounds) - layout.height * scale) / 2,
                              layout.width * scale, layout.height * scale);
    [NSGraphicsContext saveGraphicsState];
    NSShadow *shadow = [[NSShadow alloc] init];
    shadow.shadowOffset = NSMakeSize(0, -3);
    shadow.shadowBlurRadius = 10;
    shadow.shadowColor = [[NSColor blackColor] colorWithAlphaComponent:0.20];
    [shadow set];
    [[NSColor whiteColor] setFill];
    NSRectFill(sheet);
    [NSGraphicsContext restoreGraphicsState];

    CGFloat x = NSMinX(sheet), y = NSMinY(sheet);
    NSRect printable = NSMakeRect(x + layout.left * scale, y + layout.bottom * scale,
                                   (layout.right - layout.left) * scale,
                                   (layout.top - layout.bottom) * scale);
    NSBezierPath *border = [NSBezierPath bezierPathWithRect:printable];
    CGFloat dash[] = {3, 3};
    [border setLineDash:dash count:2 phase:0];
    border.lineWidth = 1;
    [[NSColor colorWithWhite:0.78 alpha:1] setStroke];
    [border stroke];
    if (self.showTarget && self.image) {
        NSRect target = NSMakeRect(x + layout.x * scale, y + layout.y * scale,
                                  layout.image_width * scale, layout.image_height * scale);
        [self.image drawInRect:target fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                      fraction:1 respectFlipped:YES hints:nil];
    }
}
@end

@interface PPDropView : NSView
@property (copy) BOOL (^openTarget)(NSURL *url);
@end

@implementation PPDropView
- (NSURL *)fileFromDrag:(id<NSDraggingInfo>)drag
{
    NSArray *urls = [drag.draggingPasteboard
        readObjectsForClasses:@[[NSURL class]]
                      options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    return urls.count == 1 ? urls.firstObject : nil;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)drag
{
    NSString *extension = [self fileFromDrag:drag].pathExtension.lowercaseString;
    return [@[@"tif", @"tiff"] containsObject:extension] ? NSDragOperationCopy : NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)drag
{
    NSURL *file = [self fileFromDrag:drag];
    return file && self.openTarget && self.openTarget(file);
}
@end

@interface PPApp : NSObject <NSApplicationDelegate, NSTextFieldDelegate>
@property (strong) NSWindow *window;
@property (strong) PPPreview *preview;
@property (strong) NSTextField *fileName, *fileDetails, *layoutDetails, *status, *colorSetting;
@property (strong) NSTextField *xPPI, *yPPI;
@property (strong) NSButton *choose, *print, *refresh;
@property (strong) NSPopUpButton *printers, *papers, *media, *quality, *feed, *orientation;
@property (strong) NSView *feedRow, *qualityRow;
@property (strong) NSURL *targetURL;
@property (copy) NSString *driverMessage, *jobMessage;
@property BOOL busy, loadingPrinters, loadingDriver, jobError;
@property (strong) dispatch_queue_t work;
@end

@implementation PPApp {
    PPTarget _target;
    PPDriver _driver;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;
    self.work = dispatch_queue_create("app.profiling-print.jobs", DISPATCH_QUEUE_SERIAL);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 980, 630)
                                            styleMask:style backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"Profiling Print";
    self.window.contentMinSize = NSMakeSize(875, 590);
    self.window.releasedWhenClosed = NO;
    [self.window center];
    [self buildWindow];
    [self buildMenu];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self refreshPrinters:nil];
}

- (void)application:(NSApplication *)app openFiles:(NSArray<NSString *> *)files
{
    if (!self.window) {
        dispatch_async(dispatch_get_main_queue(), ^{ [self application:app openFiles:files]; });
        return;
    }
    BOOL opened = files.count == 1 && [self loadTarget:[NSURL fileURLWithPath:files.firstObject]];
    [app replyToOpenOrPrint:opened ? NSApplicationDelegateReplySuccess : NSApplicationDelegateReplyFailure];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender
{
    (void)sender;
    return YES;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    (void)sender;
    if (self.busy) {
        self.jobMessage = @"Wait for the current operation to finish.";
        [self updateControls];
        return NSTerminateCancel;
    }
    return NSTerminateNow;
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    pp_close_driver(&_driver);
}

- (void)buildMenu
{
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *application = [[NSMenuItem alloc] init];
    [bar addItem:application];
    application.submenu = [[NSMenu alloc] initWithTitle:@"Profiling Print"];
    [application.submenu addItemWithTitle:@"About Profiling Print"
                                   action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [application.submenu addItem:[NSMenuItem separatorItem]];
    [application.submenu addItemWithTitle:@"Quit Profiling Print"
                                   action:@selector(terminate:) keyEquivalent:@"q"];

    NSMenuItem *file = [[NSMenuItem alloc] init];
    [bar addItem:file];
    file.submenu = [[NSMenu alloc] initWithTitle:@"File"];
    [[file.submenu addItemWithTitle:@"Open TIFF…" action:@selector(chooseTarget:) keyEquivalent:@"o"]
        setTarget:self];
    [[file.submenu addItemWithTitle:@"Print Target" action:@selector(printTarget:) keyEquivalent:@"p"]
        setTarget:self];
    [file.submenu addItem:[NSMenuItem separatorItem]];
    [file.submenu addItemWithTitle:@"Close Window" action:@selector(performClose:) keyEquivalent:@"w"];

    NSMenuItem *edit = [[NSMenuItem alloc] init];
    [bar addItem:edit];
    edit.submenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit.submenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit.submenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit.submenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit.submenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = bar;
}

- (NSPopUpButton *)picker:(NSString *)name
{
    NSPopUpButton *picker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    picker.target = self;
    picker.action = @selector(settingsChanged:);
    [picker setAccessibilityLabel:name];
    [picker setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                      forOrientation:NSLayoutConstraintOrientationHorizontal];
    return picker;
}

- (NSView *)row:(NSString *)name control:(NSView *)control
{
    NSStackView *row = stack(@[label(name, 12, NSFontWeightSemibold), control],
                             NSUserInterfaceLayoutOrientationVertical, 4);
    [control.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
    return row;
}

- (NSTextField *)resolutionField:(NSString *)name placeholder:(NSString *)placeholder
{
    NSTextField *field = [[NSTextField alloc] init];
    field.placeholderString = placeholder;
    field.delegate = self;
    field.alignment = NSTextAlignmentRight;
    field.usesSingleLineMode = YES;
    [field setAccessibilityLabel:name];
    return field;
}

- (void)buildWindow
{
    PPDropView *root = [[PPDropView alloc] init];
    self.window.contentView = root;
    [root registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    __weak PPApp *app = self;
    root.openTarget = ^BOOL(NSURL *url) { return [app loadTarget:url]; };

    self.fileName = label(@"Open a TIFF target", 20, NSFontWeightSemibold);
    self.fileName.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [self.fileName setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                             forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.fileDetails = label(@"Drag a TIFF into this window or choose a file.", 12, NSFontWeightRegular);
    self.fileDetails.textColor = NSColor.secondaryLabelColor;
    self.choose = [NSButton buttonWithTitle:@"Choose TIFF…" target:self action:@selector(chooseTarget:)];
    [self.choose setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *fileInfo = stack(@[self.fileName, self.fileDetails], NSUserInterfaceLayoutOrientationVertical, 4);
    NSStackView *header = stack(@[fileInfo, self.choose], NSUserInterfaceLayoutOrientationHorizontal, 16);

    self.preview = [[PPPreview alloc] init];
    [self.preview setAccessibilityLabel:@"Paper and target layout preview"];
    self.layoutDetails = label(@"", 12, NSFontWeightRegular);
    self.layoutDetails.textColor = NSColor.secondaryLabelColor;
    NSStackView *preview = stack(@[label(@"Layout Preview", 14, NSFontWeightSemibold),
                                  self.preview, self.layoutDetails],
                                 NSUserInterfaceLayoutOrientationVertical, 9);
    [self.preview.widthAnchor constraintEqualToAnchor:preview.widthAnchor].active = YES;
    [self.preview.heightAnchor constraintGreaterThanOrEqualToConstant:280].active = YES;

    self.printers = [self picker:@"Printer"];
    self.printers.action = @selector(selectPrinter:);
    self.refresh = [NSButton buttonWithTitle:@"Refresh" target:self action:@selector(refreshPrinters:)];
    [self.refresh setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSView *printerControls = stack(@[self.printers, self.refresh],
                                    NSUserInterfaceLayoutOrientationHorizontal, 6);
    self.papers = [self picker:@"Paper size"];
    self.orientation = [self picker:@"Orientation"];
    [self.orientation addItemsWithTitles:@[@"Portrait", @"Landscape"]];
    [self.orientation.widthAnchor constraintEqualToConstant:112].active = YES;
    NSView *paperControls = stack(@[self.papers, self.orientation],
                                  NSUserInterfaceLayoutOrientationHorizontal, 6);
    self.media = [self picker:@"Media type"];
    self.quality = [self picker:@"Print quality"];
    self.feed = [self picker:@"Paper feed"];
    self.qualityRow = [self row:@"Quality" control:self.quality];
    self.feedRow = [self row:@"Paper Feed" control:self.feed];
    self.xPPI = [self resolutionField:@"Horizontal TIFF resolution in PPI" placeholder:@"X"];
    self.yPPI = [self resolutionField:@"Vertical TIFF resolution in PPI" placeholder:@"Y"];
    NSView *ppi = stack(@[self.xPPI, label(@"×", 12, NSFontWeightRegular), self.yPPI],
                        NSUserInterfaceLayoutOrientationHorizontal, 8);
    [self.xPPI.widthAnchor constraintEqualToAnchor:self.yPPI.widthAnchor].active = YES;
    self.colorSetting = label(@"", 13, NSFontWeightMedium);
    self.colorSetting.lineBreakMode = NSLineBreakByTruncatingTail;
    NSArray *rows = @[[self row:@"Printer" control:printerControls],
                     [self row:@"Paper Size and Orientation" control:paperControls],
                     [self row:@"Media Type" control:self.media],
                     self.qualityRow, self.feedRow, [self row:@"Image Resolution (PPI)" control:ppi],
                     [self row:@"Color Adjustment" control:self.colorSetting]];
    NSStackView *settings = stack(rows, NSUserInterfaceLayoutOrientationVertical, 11);
    for (NSView *row in rows)
        [row.widthAnchor constraintEqualToAnchor:settings.widthAnchor].active = YES;
    [settings.widthAnchor constraintEqualToConstant:322].active = YES;

    NSView *body = stack(@[preview, settings], NSUserInterfaceLayoutOrientationHorizontal, 24);
    ((NSStackView *)body).alignment = NSLayoutAttributeTop;
    [preview.heightAnchor constraintEqualToAnchor:body.heightAnchor].active = YES;
    [settings.topAnchor constraintEqualToAnchor:body.topAnchor].active = YES;

    self.status = label(@"", 12, NSFontWeightRegular);
    self.status.maximumNumberOfLines = 3;
    self.status.lineBreakMode = NSLineBreakByWordWrapping;
    [self.status setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                           forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.print = [NSButton buttonWithTitle:@"Print Target" target:self action:@selector(printTarget:)];
    self.print.keyEquivalent = @"\r";
    [self.print setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSView *footer = stack(@[self.status, self.print], NSUserInterfaceLayoutOrientationHorizontal, 16);
    NSBox *separator = [[NSBox alloc] init];
    separator.boxType = NSBoxSeparator;
    NSStackView *content = stack(@[header, body, separator, footer],
                                NSUserInterfaceLayoutOrientationVertical, 16);
    [content setHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationVertical];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:content];
    for (NSView *part in content.arrangedSubviews)
        [part.widthAnchor constraintEqualToAnchor:content.widthAnchor].active = YES;
    [NSLayoutConstraint activateConstraints:@[
        [content.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:24],
        [content.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-24],
        [content.topAnchor constraintEqualToAnchor:root.topAnchor constant:18],
        [content.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-18],
        [footer.heightAnchor constraintGreaterThanOrEqualToConstant:36],
    ]];
}

- (void)chooseTarget:(id)sender
{
    (void)sender;
    if (self.busy)
        return;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    panel.allowedFileTypes = @[@"public.tiff"];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
        if (response == NSModalResponseOK && panel.URL)
            [self loadTarget:panel.URL];
    }];
}

- (BOOL)loadTarget:(NSURL *)url
{
    if (self.busy || !url.isFileURL)
        return NO;
    self.busy = YES;
    self.jobError = NO;
    self.jobMessage = @"Reading TIFF…";
    self.targetURL = nil;
    self.preview.image = nil;
    self.fileName.stringValue = url.lastPathComponent;
    self.fileDetails.stringValue = @"";
    self.xPPI.stringValue = self.yPPI.stringValue = @"";
    [self updateControls];
    dispatch_async(self.work, ^{
        PPTarget target = {0};
        PPError error;
        BOOL valid = pp_read_target(url.fileSystemRepresentation, &target, &error);
        NSString *message = valid ? nil : driverText(error.message);
        CGImageRef thumbnail = NULL;
        if (valid) {
            CGImageSourceRef image = CGImageSourceCreateWithURL((__bridge CFURLRef)url, NULL);
            if (image) {
                NSDictionary *options = @{
                    (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
                    (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform: @YES,
                    (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize: @850,
                };
                thumbnail = CGImageSourceCreateThumbnailAtIndex(image, 0, (__bridge CFDictionaryRef)options);
                CFRelease(image);
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            self.busy = NO;
            self.jobError = !valid;
            self.jobMessage = message;
            if (valid) {
                self->_target = target;
                self.targetURL = url;
                self.fileDetails.stringValue = [NSString stringWithFormat:@"%u × %u px  ·  %u-bit RGB%@",
                    target.width, target.height, (unsigned)target.bits,
                    target.embedded_profile ? @"  ·  Embedded ICC ignored" : @""];
                NSNumberFormatter *format = [[NSNumberFormatter alloc] init];
                format.numberStyle = NSNumberFormatterDecimalStyle;
                format.usesGroupingSeparator = NO;
                format.maximumFractionDigits = 9;
                self.xPPI.stringValue = target.x_ppi > 0 ? [format stringFromNumber:@(target.x_ppi)] : @"";
                self.yPPI.stringValue = target.y_ppi > 0 ? [format stringFromNumber:@(target.y_ppi)] : @"";
            } else {
                self.fileDetails.stringValue = @"Choose a single 8- or 16-bit RGB TIFF.";
            }
            if (thumbnail) {
                self.preview.image = [[NSImage alloc] initWithCGImage:thumbnail size:NSZeroSize];
                CGImageRelease(thumbnail);
            }
            [self updateControls];
        });
    });
    return YES;
}

- (void)refreshPrinters:(id)sender
{
    (void)sender;
    if (self.loadingPrinters || self.loadingDriver || self.busy)
        return;
    NSString *previous = self.printers.selectedItem.representedObject;
    self.loadingPrinters = YES;
    self.driverMessage = @"Finding printers…";
    self.jobMessage = nil;
    [self updateControls];
    dispatch_async(self.work, ^{
        cups_dest_t *destinations = NULL;
        int count = cupsGetDests(&destinations);
        NSMutableArray<NSArray<NSString *> *> *printers = [NSMutableArray array];
        NSString *preferred = nil;
        for (int i = 0; i < count; i++) {
            cups_dest_t dest = destinations[i];
            if (dest.instance)
                continue;
            NSString *queue = driverText(dest.name);
            const char *description = cupsGetOption("printer-info", dest.num_options, dest.options);
            NSString *name = description && *description ? driverText(description) : queue;
            [printers addObject:@[queue, name]];
            if (dest.is_default)
                preferred = queue;
        }
        cupsFreeDests(count, destinations);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.loadingPrinters = NO;
            [self.printers removeAllItems];
            NSInteger selected = 0;
            for (NSArray<NSString *> *entry in printers) {
                NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:entry[1] action:nil keyEquivalent:@""];
                item.representedObject = entry[0];
                item.toolTip = entry[0];
                [self.printers.menu addItem:item];
                if ([(previous ?: preferred) isEqualToString:entry[0]])
                    selected = self.printers.numberOfItems - 1;
            }
            if (self.printers.numberOfItems)
                [self.printers selectItemAtIndex:selected];
            [self selectPrinter:nil];
        });
    });
}

- (void)fillPicker:(NSPopUpButton *)picker option:(ppd_option_t *)option
{
    [picker removeAllItems];
    if (!option)
        return;
    NSInteger preferred = 0;
    for (int i = 0; i < option->num_choices; i++) {
        ppd_choice_t *choice = &option->choices[i];
        PPPaper paper;
        if (option == _driver.paper && !pp_paper(_driver, choice->choice, &paper))
            continue;
        NSString *name = driverText(choice->text);
        NSString *key = driverText(choice->choice);
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:name.length ? name : key action:nil keyEquivalent:@""];
        item.representedObject = key;
        [picker.menu addItem:item];
        if (choice->marked)
            preferred = picker.numberOfItems - 1;
    }
    if (picker.numberOfItems)
        [picker selectItemAtIndex:preferred];
}

- (void)selectPrinter:(id)sender
{
    (void)sender;
    if (self.loadingDriver)
        return;
    pp_close_driver(&_driver);
    [self.papers removeAllItems];
    [self.media removeAllItems];
    [self.quality removeAllItems];
    [self.feed removeAllItems];
    NSString *queue = self.printers.selectedItem.representedObject;
    if (!queue) {
        self.driverMessage = @"Add a printer in Printers & Scanners, then refresh.";
        [self.printers addItemWithTitle:@"No printers found"];
        [self updateControls];
        return;
    }
    self.loadingDriver = YES;
    self.driverMessage = @"Reading printer settings…";
    self.jobMessage = nil;
    [self updateControls];
    dispatch_async(self.work, ^{
        PPDriver driver;
        PPError error;
        BOOL opened = pp_open_driver(queue.UTF8String, &driver, &error);
        NSString *message = opened ? nil : driverText(error.message);
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_driver = driver;
            self.loadingDriver = NO;
            self.driverMessage = message;
            [self fillPicker:self.papers option:driver.paper];
            [self fillPicker:self.media option:driver.media];
            [self fillPicker:self.quality option:driver.quality];
            [self fillPicker:self.feed option:driver.source];
            [self updateControls];
        });
    });
}

- (double)ppiValue:(NSTextField *)field
{
    NSScanner *scanner = [NSScanner localizedScannerWithString:field.stringValue];
    double value = 0;
    return [scanner scanDouble:&value] && scanner.atEnd && isfinite(value) && value > 0 ? value : 0;
}

- (PPJob)jobWithPaper:(NSString *)paper media:(NSString *)media quality:(NSString *)quality
                 feed:(NSString *)feed
{
    return (PPJob){.paper = paper.UTF8String, .media = media.UTF8String,
                   .quality = quality.UTF8String, .source = feed.UTF8String,
                   .landscape = self.orientation.indexOfSelectedItem == 1,
                   .x_ppi = [self ppiValue:self.xPPI], .y_ppi = [self ppiValue:self.yPPI]};
}

- (void)settingsChanged:(id)sender
{
    (void)sender;
    self.jobMessage = nil;
    [self updateControls];
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    (void)notification;
    [self settingsChanged:nil];
}

- (void)updateControls
{
    BOOL available = !self.busy && !self.loadingPrinters && !self.loadingDriver;
    self.choose.enabled = !self.busy;
    self.refresh.enabled = available;
    self.printers.enabled = available && self.printers.selectedItem.representedObject != nil;
    self.papers.enabled = available && self.papers.numberOfItems > 0;
    self.media.enabled = available && self.media.numberOfItems > 0;
    self.quality.enabled = available && self.quality.numberOfItems > 0;
    self.feed.enabled = available && self.feed.numberOfItems > 0;
    self.qualityRow.hidden = !_driver.quality;
    self.feedRow.hidden = !_driver.source;
    self.orientation.enabled = !self.busy;
    self.xPPI.enabled = self.yPPI.enabled = !self.busy && self.targetURL != nil;
    self.colorSetting.stringValue = _driver.color_off ? @"Off (No Color Adjustment)" : @"Unavailable";
    self.colorSetting.textColor = _driver.color_off ? NSColor.labelColor : NSColor.secondaryLabelColor;

    NSString *paper = self.papers.selectedItem.representedObject;
    NSString *media = self.media.selectedItem.representedObject;
    NSString *quality = self.quality.selectedItem.representedObject;
    NSString *feed = self.feed.selectedItem.representedObject;
    PPJob job = [self jobWithPaper:paper media:media quality:quality feed:feed];
    PPPaper sheet;
    BOOL driverPaper = pp_paper(_driver, job.paper, &sheet);
    if (!driverPaper)
        sheet = (PPPaper){612, 792, 18, 18, 594, 774};
    PPTarget previewTarget = _target;
    previewTarget.x_ppi = job.x_ppi;
    previewTarget.y_ppi = job.y_ppi;
    PPLayout layout = {0};
    PPError error;
    BOOL fits = self.targetURL && pp_layout(previewTarget, sheet, job.landscape, &layout, &error);
    NSString *layoutError = self.targetURL && !fits ? driverText(error.message) : nil;
    if (!fits) {
        PPTarget empty = {.width = 1, .height = 1, .x_ppi = 72, .y_ppi = 72};
        pp_layout(empty, sheet, job.landscape, &layout, &error);
    }
    self.preview.targetLayout = layout;
    self.preview.showTarget = fits;
    [self.preview setNeedsDisplay:YES];
    self.layoutDetails.stringValue = fits ?
        [NSString stringWithFormat:@"Target %.2f × %.2f in  ·  Actual size", layout.image_width / 72, layout.image_height / 72] :
        (driverPaper ? @"Dashed line shows the printable area." : @"Letter preview  ·  Select a printer and paper size");

    NSString *validation = self.driverMessage;
    BOOL driverValid = NO;
    if (!validation && _driver.ppd) {
        int count;
        cups_option_t *options;
        driverValid = pp_job_options(_driver, job, &sheet, &count, &options, &error);
        if (!driverValid)
            validation = driverText(error.message);
        cupsFreeOptions(count, options);
    }
    self.print.enabled = available && fits && driverValid;
    self.status.stringValue = self.jobMessage ?: validation ?: layoutError ?:
        (self.targetURL ? @"One copy will print at the target’s specified size." : @"Choose an RGB TIFF to print.");
    self.status.textColor = self.jobMessage && self.jobError ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
}

- (void)printTarget:(id)sender
{
    (void)sender;
    [self.window makeFirstResponder:nil];
    [self updateControls];
    if (!self.print.enabled)
        return;

    NSString *queue = self.printers.selectedItem.representedObject;
    NSString *paper = self.papers.selectedItem.representedObject;
    NSString *media = self.media.selectedItem.representedObject;
    NSString *quality = self.quality.selectedItem.representedObject;
    NSString *feed = self.feed.selectedItem.representedObject;
    NSURL *url = self.targetURL;
    PPJob job = [self jobWithPaper:paper media:media quality:quality feed:feed];
    self.busy = YES;
    self.jobError = NO;
    self.jobMessage = @"Preparing print job…";
    [self updateControls];
    dispatch_async(self.work, ^{
        /* The block retains the NSStrings whose UTF-8 values are used by CUPS. */
        PPJob settings = job;
        settings.paper = paper.UTF8String;
        settings.media = media.UTF8String;
        settings.quality = quality.UTF8String;
        settings.source = feed.UTF8String;
        PPError error;
        int identifier = pp_print_target(queue.UTF8String, url.fileSystemRepresentation,
                                         url.lastPathComponent.UTF8String, settings, &error);
        NSString *result = identifier ? [NSString stringWithFormat:@"Queued %@-%d", queue, identifier] :
                                       driverText(error.message);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.busy = NO;
            self.jobError = identifier == 0;
            self.jobMessage = result;
            [self updateControls];
        });
    });
}
@end

int main(void)
{
    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        PPApp *delegate = [[PPApp alloc] init];
        application.delegate = delegate;
        [application run];
        application.delegate = nil;
    }
    return 0;
}
