#include "printer.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void normalize(const char *input, char *output, size_t size)
{
    while (*input && size > 1) {
        unsigned char c = (unsigned char)*input++;
        if (isalnum(c)) {
            *output++ = (char)tolower(c);
            size--;
        }
    }
    *output = '\0';
}

static ppd_option_t *option_named(ppd_file_t *ppd, const char *const names[])
{
    for (size_t i = 0; names[i]; i++) {
        ppd_option_t *option = ppdFindOption(ppd, names[i]);
        if (option && option->ui == PPD_UI_PICKONE && option->num_choices)
            return option;
    }
    return NULL;
}

static bool explicit_off(const char *name)
{
    return strstr(name, "nocoloradjustment") || strstr(name, "nocolouradjustment") ||
           strstr(name, "nocolormanagement") || strstr(name, "nocolourmanagement") ||
           strstr(name, "nocolorcorrection") || strstr(name, "nocolourcorrection") ||
           strcmp(name, "uncorrected") == 0;
}

static ppd_choice_t *color_off(ppd_file_t *ppd)
{
    ppd_option_t *epson = ppdFindOption(ppd, "EPIJ_CMat");
    if (epson && ppdFindOption(ppd, "EPIJ_Medi")) {
        /* Epson's InkjetPrinter2 PPDs use value 3 for No Color Adjustment. */
        ppd_choice_t *off = ppdFindChoice(epson, "3");
        if (off)
            return off;
    }
    ppd_choice_t *off = NULL;
    for (ppd_option_t *option = ppdFirstOption(ppd); option; option = ppdNextOption(ppd)) {
        char key[PPD_MAX_NAME], label[PPD_MAX_TEXT];
        normalize(option->keyword, key, sizeof(key));
        normalize(option->text, label, sizeof(label));
        if (option->ui != PPD_UI_PICKONE ||
            strcmp(key, "apcolormatchingmode") == 0 || strcmp(key, "colormodel") == 0)
            continue;
        bool color_option = strstr(key, "color") || strstr(label, "color") ||
                            strstr(key, "colour") || strstr(label, "colour");
        if (!color_option)
            continue;

        bool adjustment = !explicit_off(key) && !explicit_off(label) &&
                          (strstr(key, "adjust") || strstr(key, "manag") ||
                           strstr(key, "correct") || strstr(label, "adjust") ||
                           strstr(label, "manag") || strstr(label, "correct") ||
                           strcmp(key, "epcolor") == 0 || strcmp(key, "epcolormode") == 0 ||
                           strcmp(key, "epsoncolormode") == 0);
        for (int i = 0; i < option->num_choices; i++) {
            ppd_choice_t *choice = &option->choices[i];
            char name[PPD_MAX_NAME], text[PPD_MAX_TEXT];
            normalize(choice->choice, name, sizeof(name));
            normalize(choice->text, text, sizeof(text));
            if (explicit_off(name) || explicit_off(text))
                return choice;
            if (adjustment && !off &&
                (strcmp(name, "off") == 0 || strcmp(name, "disabled") == 0 ||
                 strcmp(text, "off") == 0 || strcmp(text, "disabled") == 0 ||
                 (strcmp(name, "none") == 0 && strcmp(text, "none") == 0)))
                off = choice;
        }
    }
    return off;
}

void pp_inspect_driver(ppd_file_t *ppd, PPDriver *driver)
{
    static const char *const paper_names[] = {"PageSize", NULL};
    static const char *const media_names[] = {"EPIJ_Medi", "MediaType", "EPMediaType", "EpsonMediaType",
                                             "CNIJMediaType", NULL};
    static const char *const quality_names[] = {"EPIJ_Qual", "PrintQuality", "EPPrintQuality", "StpQuality",
                                                "Quality", "cupsPrintQuality", "Resolution", NULL};
    static const char *const source_names[] = {"EPIJ_FdSo", "InputSlot", "MediaSource", "EPInputSlot", NULL};
    ppdMarkDefaults(ppd);
    *driver = (PPDriver){
        .ppd = ppd,
        .paper = option_named(ppd, paper_names),
        .media = option_named(ppd, media_names),
        .quality = option_named(ppd, quality_names),
        .source = option_named(ppd, source_names),
        .color_off = color_off(ppd),
    };
}

bool pp_open_driver(const char *queue, PPDriver *driver, PPError *error)
{
    *driver = (PPDriver){0};
    const char *path = cupsGetPPD(queue);
    if (!path)
        return pp_error(error, "Could not read this queue's driver options. %s",
                        cupsLastErrorString());
    ppd_file_t *ppd = ppdOpenFile(path);
    unlink(path);
    if (!ppd)
        return pp_error(error, "Could not open this queue's printer description.");

    pp_inspect_driver(ppd, driver);
    cups_dest_t *destination = cupsGetNamedDest(CUPS_HTTP_DEFAULT, queue, NULL);
    if (destination) {
        cupsMarkOptions(ppd, destination->num_options, destination->options);
        cupsFreeDests(1, destination);
    }
    return true;
}

bool pp_paper(PPDriver driver, const char *name, PPPaper *paper)
{
    if (!name || !driver.paper)
        return false;
    ppd_choice_t *choice = ppdFindChoice(driver.paper, name);
    ppd_size_t *size = ppdPageSize(driver.ppd, name);
    if (!choice || !size)
        return false;

    char key[PPD_MAX_NAME], label[PPD_MAX_TEXT];
    normalize(name, key, sizeof(key));
    normalize(choice->text, label, sizeof(label));
    if (strstr(key, "borderless") || strstr(key, "fullbleed") ||
        strstr(key, "overspray") || strstr(key, "nomargins") || strstr(key, "nmgn") ||
        strstr(label, "borderless") || strstr(key, "cddvd") || strstr(key, "manucdr") ||
        (choice->code && strstr(choice->code, "cupsBorderlessScalingFactor")))
        return false;

    /* A full-bleed mode can cause Epson drivers to enlarge the target. */
    if (!isfinite(size->width) || !isfinite(size->length) ||
        !isfinite(size->left) || !isfinite(size->bottom) || !isfinite(size->right) || !isfinite(size->top) ||
        size->width < 3 || size->length < 3 || size->width > 14400 || size->length > 14400 ||
        size->left < 0 || size->bottom < 0 ||
        size->right > size->width + 0.01 || size->top > size->length + 0.01 ||
        size->right <= size->left || size->top <= size->bottom ||
        (size->left < 0.01 && size->bottom < 0.01 &&
         size->width - size->right < 0.01 && size->length - size->top < 0.01))
        return false;

    *paper = (PPPaper){size->width, size->length, size->left, size->bottom,
                       size->right > size->width ? size->width : size->right,
                       size->top > size->length ? size->length : size->top};
    return true;
}

void pp_close_driver(PPDriver *driver)
{
    if (driver->ppd)
        ppdClose(driver->ppd);
    *driver = (PPDriver){0};
}

static const char *choice_value(ppd_option_t *option, const char *value)
{
    if (!option)
        return NULL;
    if (value)
        return ppdFindChoice(option, value) ? value : NULL;
    for (int i = 0; i < option->num_choices; i++)
        if (option->choices[i].marked)
            return option->choices[i].choice;
    return ppdFindChoice(option, option->defchoice) ? option->defchoice : NULL;
}

static int add_if_supported(ppd_file_t *ppd, const char *key, const char *value,
                            int count, cups_option_t **options)
{
    ppd_option_t *option = ppdFindOption(ppd, key);
    if (option && ppdFindChoice(option, value))
        return cupsAddOption(key, value, count, options);
    return count;
}

static ppd_choice_t *preset_choice(const char *preset, ppd_option_t *option)
{
    size_t key_length = strlen(option->keyword);
    while (*preset) {
        size_t length = strcspn(preset, "\r\n");
        if (length > key_length + 2 && preset[0] == '*' &&
            strncmp(preset + 1, option->keyword, key_length) == 0 &&
            (preset[key_length + 1] == ' ' || preset[key_length + 1] == '\t')) {
            const char *value = preset + key_length + 2;
            value += strspn(value, " \t");
            size_t value_length = strcspn(value, " \t\r\n");
            char name[PPD_MAX_NAME];
            if (value_length == 0 || value_length >= sizeof(name))
                return NULL;
            memcpy(name, value, value_length);
            name[value_length] = '\0';
            return ppdFindChoice(option, name);
        }
        preset += length;
        preset += strspn(preset, "\r\n");
    }
    return NULL;
}

static const char *epson_resolution(PPDriver driver, const char *media, const char *quality)
{
    ppd_option_t *resolution = ppdFindOption(driver.ppd, "Resolution");
    if (!resolution || !quality || strcmp(driver.quality->keyword, "EPIJ_Qual") != 0)
        return NULL;

    /* Epson's photo presets pair a vendor quality with the host raster resolution. */
    const char *result = NULL;
    for (ppd_attr_t *preset = ppdFindAttr(driver.ppd, "APPrinterPreset", NULL); preset;
         preset = ppdFindNextAttr(driver.ppd, "APPrinterPreset", NULL)) {
        if (!preset->value)
            continue;
        ppd_choice_t *preset_media = preset_choice(preset->value, driver.media);
        ppd_choice_t *preset_quality = preset_choice(preset->value, driver.quality);
        ppd_choice_t *preset_resolution = preset_choice(preset->value, resolution);
        if (!preset_media || strcmp(preset_media->choice, media) != 0 ||
            !preset_quality || strcmp(preset_quality->choice, quality) != 0 || !preset_resolution)
            continue;
        if (result && strcmp(result, preset_resolution->choice) != 0)
            return NULL;
        result = preset_resolution->choice;
    }
    return result;
}

static int epson_options(PPDriver driver, const char *paper, const char *media, const char *quality,
                         int count, cups_option_t **options)
{
    static const char *const settings[][2] = {
        {"EPIJ_Ink_", "1"},     /* Color, including AccuPhoto on the P400. */
        {"EPIJ_Mode", "3"},     /* Advanced, enabling explicit quality and correction. */
        {"EPIJ_OSColMat", "1"}, /* Do not select the driver's ColorSync mode. */
        {"EPIJ_HdofClSp", "0"}, /* Do not request the driver's Generic RGB handoff. */
        {"EPIJ_Hori", "0"},     /* Mirror image off. */
    };
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++)
        count = add_if_supported(driver.ppd, settings[i][0], settings[i][1], count, options);
    count = add_if_supported(driver.ppd, "MediaType", media, count, options);
    const char *resolution = epson_resolution(driver, media, quality);
    if (resolution)
        count = cupsAddOption("Resolution", resolution, count, options);

    /* Epson exposes the same sheet size in both its own ticket and PageSize. */
    char base[PPD_MAX_NAME];
    size_t length = strcspn(paper, ".");
    memcpy(base, paper, length);
    base[length] = '\0';
    ppd_choice_t *base_choice = ppdFindChoice(driver.paper, base);
    ppd_option_t *size = ppdFindOption(driver.ppd, "EPIJ_Size");
    if (base_choice && size) {
        for (int i = 0; i < size->num_choices; i++) {
            if (strcasecmp(base_choice->text, size->choices[i].text) == 0) {
                count = cupsAddOption(size->keyword, size->choices[i].choice, count, options);
                break;
            }
        }
    }
    /* Specialty feeds in EPIJ_PSrc are separate from the EPIJ_FdSo tray selection. */
    ppd_choice_t *selected = ppdFindChoice(driver.paper, paper);
    ppd_option_t *feed = ppdFindOption(driver.ppd, "EPIJ_PSrc");
    if (selected && feed) {
        const char *source = NULL;
        for (int i = 0; i < feed->num_choices; i++) {
            ppd_choice_t *choice = &feed->choices[i];
            if (choice->text[0] && strstr(selected->text, choice->text))
                source = choice->choice;
        }
        if (source)
            count = cupsAddOption(feed->keyword, source, count, options);
        else if (paper[length] == '\0')
            count = add_if_supported(driver.ppd, feed->keyword, "2", count, options);
    }
    return count;
}

bool pp_job_options(PPDriver driver, PPJob job, PPPaper *paper, int *count,
                    cups_option_t **options, PPError *error)
{
    *count = 0;
    *options = NULL;
    if (!driver.color_off)
        return pp_error(error, "This queue does not expose a No Color Adjustment setting. "
                        "On a Mac, add the printer using its Epson driver in Printers & Scanners.");
    if (!pp_paper(driver, job.paper, paper))
        return pp_error(error, "Choose a non-borderless paper size supported by the driver.");
    const char *media = choice_value(driver.media, job.media);
    const char *quality = choice_value(driver.quality, job.quality);
    const char *source = choice_value(driver.source, job.source);
    if (!media)
        return pp_error(error, "Choose a media type supported by the driver.");
    if ((job.quality && !quality) || (job.source && !source))
        return pp_error(error, "Choose a quality and paper feed supported by the driver.");

    *count = cupsAddOption(driver.paper->keyword, job.paper, *count, options);
    *count = cupsAddOption(driver.media->keyword, media, *count, options);
    *count = cupsAddOption(driver.color_off->option->keyword,
                           driver.color_off->choice, *count, options);
    if (quality)
        *count = cupsAddOption(driver.quality->keyword, quality, *count, options);
    if (source)
        *count = cupsAddOption(driver.source->keyword, source, *count, options);
    *count = add_if_supported(driver.ppd, "ColorModel", "RGB", *count, options);
    if (strcmp(driver.media->keyword, "EPIJ_Medi") == 0)
        *count = epson_options(driver, job.paper, media, quality, *count, options);
    static const char *const settings[][2] = {
        {"document-format", "application/pdf"},
        {"print-color-mode", "color"},
        {"print-scaling", "none"},
        {"orientation-requested", "3"},
        {"sides", "one-sided"},
        {"copies", "1"},
        {"number-up", "1"},
        {"job-sheets", "none"},
#ifdef __APPLE__
        /* Apple's raster filter uses application matching to bypass ColorSync. */
        {"AP_ColorMatchingMode", "AP_ApplicationColorMatching"},
#else
        /* Linux cups-filters uses this switch to bypass its profile lookup. */
        {"cm-calibration", "true"},
#endif
    };
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++)
        *count = cupsAddOption(settings[i][0], settings[i][1], *count, options);

    ppdMarkDefaults(driver.ppd);
    if (cupsMarkOptions(driver.ppd, *count, *options)) {
        cupsFreeOptions(*count, *options);
        *count = 0;
        *options = NULL;
        return pp_error(error, "The driver reports a conflict among paper, media, feed, quality, "
                        "or color settings. Choose a compatible combination.");
    }
    return true;
}

int pp_print_target(const char *queue, const char *path, const char *title,
                    PPJob job, PPError *error)
{
    PPDriver driver;
    if (!pp_open_driver(queue, &driver, error))
        return 0;
    PPPaper paper;
    int count;
    cups_option_t *options;
    bool valid = pp_job_options(driver, job, &paper, &count, &options, error);
    pp_close_driver(&driver);
    if (!valid)
        return 0;

    /* Create a private spool file and remove it after the submission completes. */
    char spool[1024];
    int descriptor = cupsTempFd(spool, sizeof(spool));
    if (descriptor < 0) {
        cupsFreeOptions(count, options);
        pp_error(error, "Could not create the temporary print file. %s", strerror(errno));
        return 0;
    }

    int id = 0;
    FILE *pdf = fdopen(descriptor, "wb");
    if (!pdf) {
        pp_error(error, "Could not open the temporary print file. %s", strerror(errno));
        close(descriptor);
    } else {
        valid = pp_write_pdf(pdf, path, job.x_ppi, job.y_ppi, paper, job.landscape, error);
        if (fclose(pdf) && valid)
            valid = pp_error(error, "Could not finish the temporary print file. %s", strerror(errno));
        if (valid) {
            id = cupsPrintFile(queue, spool, title, count, options);
            if (!id)
                pp_error(error, "The print queue did not accept the job. %s", cupsLastErrorString());
        }
    }
    unlink(spool);
    cupsFreeOptions(count, options);
    return id;
}
