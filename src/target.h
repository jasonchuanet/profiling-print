#ifndef PROFILING_PRINT_TARGET_H
#define PROFILING_PRINT_TARGET_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    char message[768];
} PPError;

typedef struct {
    uint32_t width, height;
    uint16_t bits, orientation;
    double x_ppi, y_ppi;
    bool embedded_profile;
} PPTarget;

/* Paper and printable bounds are expressed in points, from the lower left. */
typedef struct {
    double width, height;
    double left, bottom, right, top;
} PPPaper;

typedef struct {
    double width, height;
    double left, bottom, right, top;
    double x, y, image_width, image_height;
    bool landscape;
} PPLayout;

bool pp_error(PPError *error, const char *format, ...);
bool pp_read_target(const char *path, PPTarget *target, PPError *error);
bool pp_layout(PPTarget target, PPPaper paper, bool landscape,
               PPLayout *layout, PPError *error);
bool pp_write_pdf(FILE *pdf, const char *path, double x_ppi, double y_ppi,
                  PPPaper paper, bool landscape, PPError *error);

#endif
