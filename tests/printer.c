#include "printer.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char header[] =
    "*PPD-Adobe: \"4.3\"\n"
    "*FormatVersion: \"4.3\"\n"
    "*LanguageVersion: English\n"
    "*LanguageEncoding: ISOLatin1\n"
    "*PCFileName: \"TARGET.PPD\"\n"
    "*Manufacturer: \"Test\"\n"
    "*ModelName: \"Target Test Printer\"\n"
    "*NickName: \"Target Test Printer\"\n"
    "*ColorDevice: True\n"
    "*OpenUI *PageSize/Paper Size: PickOne\n"
    "*DefaultPageSize: Letter\n"
    "*PageSize Letter/US Letter: \"\"\n"
    "*PageSize Letter.NMgn/US Letter Borderless: \"\"\n"
    "*CloseUI: *PageSize\n"
    "*DefaultImageableArea: Letter\n"
    "*ImageableArea Letter: \"18 20 594 766\"\n"
    "*ImageableArea Letter.NMgn: \"0 0 612 792\"\n"
    "*DefaultPaperDimension: Letter\n"
    "*PaperDimension Letter: \"612 792\"\n"
    "*PaperDimension Letter.NMgn: \"612 792\"\n"
    "*OpenUI *MediaType/Media Type: PickOne\n"
    "*DefaultMediaType: 0\n"
    "*MediaType 0/Plain: \"\"\n"
    "*MediaType 27/Premium Luster: \"\"\n"
    "*CloseUI: *MediaType\n";

static const char epson[] =
    "*OpenUI *EPIJ_Medi/Media Type: PickOne\n"
    "*DefaultEPIJ_Medi: 0\n"
    "*EPIJ_Medi 0/Plain: \"\"\n"
    "*EPIJ_Medi 27/Premium Luster: \"\"\n"
    "*CloseUI: *EPIJ_Medi\n"
    "*OpenUI *EPIJ_CMat/Color Settings: PickOne\n"
    "*DefaultEPIJ_CMat: 1\n"
    "*EPIJ_CMat 1/Photo Enhance: \"\"\n"
    "*EPIJ_CMat 3/Off (No Color Adjustment): \"\"\n"
    "*CloseUI: *EPIJ_CMat\n"
    "*OpenUI *EPIJ_Qual/Quality: PickOne\n"
    "*DefaultEPIJ_Qual: 33\n"
    "*EPIJ_Qual 33/Fine: \"\"\n"
    "*EPIJ_Qual 52/SuperPhoto: \"\"\n"
    "*CloseUI: *EPIJ_Qual\n"
    "*OpenUI *EPIJ_FdSo/Paper Source: PickOne\n"
    "*DefaultEPIJ_FdSo: 11\n"
    "*EPIJ_FdSo 11/Auto Select: \"\"\n"
    "*EPIJ_FdSo 0/Rear Paper Feeder: \"\"\n"
    "*CloseUI: *EPIJ_FdSo\n"
    "*OpenUI *EPIJ_HdofClSp/Use Generic RGB: PickOne\n"
    "*DefaultEPIJ_HdofClSp: 1\n"
    "*EPIJ_HdofClSp 0/Off: \"\"\n"
    "*EPIJ_HdofClSp 1/On: \"\"\n"
    "*CloseUI: *EPIJ_HdofClSp\n"
    "*OpenUI *Resolution/Resolution: PickOne\n"
    "*DefaultResolution: 360x360dpi\n"
    "*Resolution 360x360dpi/360 x 360 dpi: \"\"\n"
    "*Resolution 720x720dpi/720 x 720 dpi: \"\"\n"
    "*CloseUI: *Resolution\n"
    "*APPrinterPreset LusterPhoto/Photo on Luster: \"\n"
    "*EPIJ_Medi 27\n"
    "*EPIJ_Qual 52\n"
    "*Resolution 720x720dpi\"\n"
    "*UIConstraints: *EPIJ_Qual 52 *EPIJ_Medi 0\n";

static PPDriver fixture(const char *options)
{
    FILE *file = tmpfile();
    assert(file);
    fputs(header, file);
    fputs(options, file);
    rewind(file);
    ppd_file_t *ppd = ppdOpen(file);
    fclose(file);
    assert(ppd);
    PPDriver driver;
    pp_inspect_driver(ppd, &driver);
    return driver;
}

static void expect(cups_option_t *options, int count, const char *key, const char *expected)
{
    const char *value = cupsGetOption(key, count, options);
    if (!value || strcmp(value, expected) != 0)
        fprintf(stderr, "Expected %s=%s, got %s\n", key, expected, value ? value : "(missing)");
    assert(value && strcmp(value, expected) == 0);
}

int main(int argc, char **argv)
{
    PPPaper paper;
    PPError error;
    int count;
    cups_option_t *options;

    /* Also inspect a real PPD when provided as a local test input. */
    if (argc == 5 || argc == 6) {
        ppd_file_t *ppd = ppdOpenFile(argv[1]);
        assert(ppd);
        PPDriver driver;
        pp_inspect_driver(ppd, &driver);
        PPJob job = {.paper = argv[2], .media = argv[3], .quality = argv[4],
                     .source = argc == 6 ? argv[5] : NULL};
        if (!pp_job_options(driver, job, &paper, &count, &options, &error)) {
            fprintf(stderr, "%s\n", error.message);
            return 1;
        }
        for (int i = 0; i < count; i++)
            printf("%s=%s\n", options[i].name, options[i].value);
        cupsFreeOptions(count, options);
        pp_close_driver(&driver);
        return 0;
    }

    PPDriver driver = fixture(epson);
    PPJob job = {.paper = "Letter", .media = "27", .quality = "52", .source = "0"};
    assert(pp_job_options(driver, job, &paper, &count, &options, &error));
    expect(options, count, "EPIJ_CMat", "3");
    expect(options, count, "EPIJ_Medi", "27");
    expect(options, count, "MediaType", "27");
    expect(options, count, "EPIJ_Qual", "52");
    expect(options, count, "EPIJ_FdSo", "0");
    expect(options, count, "EPIJ_HdofClSp", "0");
    expect(options, count, "Resolution", "720x720dpi");
    expect(options, count, "PageSize", "Letter");
    expect(options, count, "print-scaling", "none");
#ifdef __APPLE__
    expect(options, count, "AP_ColorMatchingMode", "AP_ApplicationColorMatching");
#else
    expect(options, count, "cm-calibration", "true");
#endif
    assert(paper.left == 18 && paper.bottom == 20 && paper.right == 594 && paper.top == 766);
    cupsFreeOptions(count, options);

    job.media = "0";
    job.quality = "33";
    job.source = NULL;
    ppdMarkDefaults(driver.ppd);
    assert(pp_job_options(driver, job, &paper, &count, &options, &error));
    expect(options, count, "EPIJ_FdSo", "11");
    assert(!cupsGetOption("Resolution", count, options));
    cupsFreeOptions(count, options);

    job.quality = "52";
    assert(!pp_job_options(driver, job, &paper, &count, &options, &error));
    assert(strstr(error.message, "conflict"));
    job.paper = "Letter.NMgn";
    assert(!pp_job_options(driver, job, &paper, &count, &options, &error));
    pp_close_driver(&driver);

    driver = fixture(
        "*OpenUI *ColorMode/Color Mode: PickOne\n"
        "*DefaultColorMode: On\n"
        "*ColorMode On/Color: \"\"\n"
        "*ColorMode Off/Black and White: \"\"\n"
        "*CloseUI: *ColorMode\n");
    assert(!driver.color_off);
    job.paper = "Letter";
    assert(!pp_job_options(driver, job, &paper, &count, &options, &error));
    assert(strstr(error.message, "does not expose"));
    pp_close_driver(&driver);
    puts("Driver off mode, media, margins, and conflict checks passed.");
    return 0;
}
