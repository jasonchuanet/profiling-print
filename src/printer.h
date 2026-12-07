#ifndef PROFILING_PRINT_PRINTER_H
#define PROFILING_PRINT_PRINTER_H

#include "target.h"

#include <cups/cups.h>
#include <cups/ppd.h>

typedef struct {
    ppd_file_t *ppd;
    ppd_option_t *paper, *media, *quality, *source;
    ppd_choice_t *color_off;
} PPDriver;

typedef struct {
    const char *paper, *media, *quality, *source;
    bool landscape;
    double x_ppi, y_ppi;
} PPJob;

bool pp_open_driver(const char *queue, PPDriver *driver, PPError *error);
void pp_close_driver(PPDriver *driver);
/* Takes ownership of an open PPD. */
void pp_inspect_driver(ppd_file_t *ppd, PPDriver *driver);
bool pp_paper(PPDriver driver, const char *name, PPPaper *paper);
bool pp_job_options(PPDriver driver, PPJob job, PPPaper *paper, int *count,
                    cups_option_t **options, PPError *error);
int pp_print_target(const char *queue, const char *path, const char *title,
                    PPJob job, PPError *error);

#endif
