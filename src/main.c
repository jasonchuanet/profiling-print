#include "printer.h"

#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void usage(FILE *file)
{
    fputs(
        "Profiling Print\n"
        "  profiling-print printers\n"
        "  profiling-print options QUEUE\n"
        "  profiling-print inspect INPUT.tif\n"
        "  profiling-print print --printer QUEUE --paper SIZE --media TYPE\n"
        "      [--quality QUALITY] [--feed SOURCE] [--landscape] [--ppi PPI] INPUT.tif\n"
        "  profiling-print pdf [--paper letter|a4|WIDTHxHEIGHT] [--landscape]\n"
        "      [--ppi PPI] INPUT.tif OUTPUT.pdf\n"
        "\nUse 'options' to find driver values. PDF custom dimensions are in points.\n",
        file);
}

static int fail(PPError error)
{
    fprintf(stderr, "Profiling Print: %s\n", error.message);
    return EXIT_FAILURE;
}

static void show_choices(PPDriver driver, ppd_option_t *option, const char *label)
{
    if (!option)
        return;
    printf("%s (%s)\n", label, option->keyword);
    for (int i = 0; i < option->num_choices; i++) {
        ppd_choice_t *choice = &option->choices[i];
        PPPaper paper;
        if (option == driver.paper && !pp_paper(driver, choice->choice, &paper))
            continue;
        printf("  %-24s %s%s\n", choice->choice, choice->text,
               choice->marked ? " [default]" : "");
    }
}

static int show_driver(const char *queue)
{
    PPDriver driver;
    PPError error;
    if (!pp_open_driver(queue, &driver, &error))
        return fail(error);
    puts(driver.ppd->nickname ? driver.ppd->nickname : queue);
    show_choices(driver, driver.paper, "Paper size");
    show_choices(driver, driver.media, "Media type");
    show_choices(driver, driver.quality, "Quality");
    show_choices(driver, driver.source, "Paper feed");
    if (driver.color_off)
        printf("Color adjustment off (%s=%s)\n", driver.color_off->option->keyword,
               driver.color_off->choice);
    else
        puts("This queue does not expose a No Color Adjustment setting.");
    pp_close_driver(&driver);
    return EXIT_SUCCESS;
}

static int show_target(const char *path)
{
    PPTarget target;
    PPError error;
    if (!pp_read_target(path, &target, &error))
        return fail(error);
    printf("%u × %u pixels · %u-bit RGB\n",
           (unsigned)target.width, (unsigned)target.height, (unsigned)target.bits);
    if (target.x_ppi && target.y_ppi)
        printf("Resolution %.8g × %.8g PPI\n", target.x_ppi, target.y_ppi);
    else
        puts("Resolution missing. Specify --ppi for printing or PDF export.");
    printf("Embedded ICC profile %s\n", target.embedded_profile ? "present (ignored)" : "absent");
    return EXIT_SUCCESS;
}

static bool export_pdf(const char *input, const char *output, PPJob job, PPError *error)
{
    double width = 612, height = 792;
    if (job.paper && strcasecmp(job.paper, "a4") == 0) {
        width = 210.0 * 72 / 25.4;
        height = 297.0 * 72 / 25.4;
    } else if (job.paper && strcasecmp(job.paper, "letter") != 0) {
        char remainder;
        if (sscanf(job.paper, "%lfx%lf%c", &width, &height, &remainder) != 2)
            return pp_error(error, "Choose letter, a4, or WIDTHxHEIGHT in points for PDF export.");
    }
    PPPaper paper = {width, height, 0, 0, width, height};
    const char suffix[] = ".XXXXXX";
    char *temporary = malloc(strlen(output) + sizeof(suffix));
    if (!temporary)
        return pp_error(error, "Could not allocate the output path.");
    strcpy(temporary, output);
    strcat(temporary, suffix);

    int descriptor = mkstemp(temporary);
    if (descriptor < 0) {
        bool result = pp_error(error, "Could not create the PDF. %s", strerror(errno));
        free(temporary);
        return result;
    }
    FILE *file = fdopen(descriptor, "wb");
    bool ok = false;
    if (file) {
        ok = pp_write_pdf(file, input, job.x_ppi, job.y_ppi, paper, job.landscape, error);
        if (fclose(file) && ok)
            ok = pp_error(error, "Could not finish the PDF. %s", strerror(errno));
    } else {
        pp_error(error, "Could not open the PDF for writing. %s", strerror(errno));
        close(descriptor);
    }
    if (ok && link(temporary, output))
        ok = pp_error(error, "Could not save the PDF to %s. %s", output, strerror(errno));
    unlink(temporary);
    free(temporary);
    return ok;
}

static int run_job(int argc, char **argv, bool print)
{
    static const struct option options[] = {
        {"printer", required_argument, NULL, 'd'}, {"paper", required_argument, NULL, 'p'},
        {"media", required_argument, NULL, 'm'}, {"quality", required_argument, NULL, 'q'},
        {"feed", required_argument, NULL, 'f'}, {"ppi", required_argument, NULL, 'r'},
        {"landscape", no_argument, NULL, 'l'}, {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    PPJob job = {0};
    const char *queue = NULL;
    PPError error;
    for (int flag; (flag = getopt_long(argc, argv, "d:p:m:q:f:r:lh", options, NULL)) != -1; ) {
        switch (flag) {
        case 'd': queue = optarg; break;
        case 'p': job.paper = optarg; break;
        case 'm': job.media = optarg; break;
        case 'q': job.quality = optarg; break;
        case 'f': job.source = optarg; break;
        case 'l': job.landscape = true; break;
        case 'r': {
            char *end;
            double ppi = strtod(optarg, &end);
            if (*end || !isfinite(ppi) || ppi <= 0) {
                pp_error(&error, "--ppi must be a positive number.");
                return fail(error);
            }
            job.x_ppi = job.y_ppi = ppi;
            break;
        }
        case 'h':
            usage(stdout);
            return EXIT_SUCCESS;
        default:
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    if (print && argc - optind == 1 && queue && job.paper && job.media) {
        const char *input = argv[optind];
        const char *slash = strrchr(input, '/');
        int id = pp_print_target(queue, input, slash ? slash + 1 : input, job, &error);
        if (!id)
            return fail(error);
        printf("Queued %s-%d\n", queue, id);
        return EXIT_SUCCESS;
    }
    if (!print && argc - optind == 2 && !queue && !job.media && !job.quality && !job.source)
        return export_pdf(argv[optind], argv[optind + 1], job, &error) ? EXIT_SUCCESS : fail(error);

    usage(stderr);
    return EXIT_FAILURE;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "printers") == 0) {
        cups_dest_t *destinations = NULL;
        int count = cupsGetDests(&destinations);
        for (int i = 0; i < count; i++) {
            cups_dest_t dest = destinations[i];
            if (!dest.instance)
                printf("%s%s\n", dest.name, dest.is_default ? " [default]" : "");
        }
        if (!count)
            puts("No CUPS queues found.");
        cupsFreeDests(count, destinations);
        return EXIT_SUCCESS;
    }
    if (argc == 3 && strcmp(argv[1], "options") == 0)
        return show_driver(argv[2]);
    if (argc == 3 && strcmp(argv[1], "inspect") == 0)
        return show_target(argv[2]);
    if (argc >= 2 && strcmp(argv[1], "print") == 0)
        return run_job(argc - 1, argv + 1, true);
    if (argc >= 2 && strcmp(argv[1], "pdf") == 0)
        return run_job(argc - 1, argv + 1, false);
    bool help = argc == 2 && strcmp(argv[1], "--help") == 0;
    usage(help ? stdout : stderr);
    return help ? EXIT_SUCCESS : EXIT_FAILURE;
}
