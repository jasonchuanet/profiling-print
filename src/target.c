#include "target.h"

#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <tiffio.h>
#include <zlib.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif

static const uint64_t max_image_bytes = 384 * UINT64_C(1024) * 1024;

bool pp_error(PPError *error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(error->message, sizeof(error->message), format, args);
    va_end(args);
    return false;
}

static int tiff_error(TIFF *tiff, void *context, const char *module,
                      const char *format, va_list args)
{
    (void)tiff;
    (void)module;
    PPError *error = context;
    vsnprintf(error->message, sizeof(error->message), format, args);
    return 1;
}

static TIFF *open_target(const char *path, PPTarget *target, uint16_t *planar,
                         PPError *error)
{
    error->message[0] = '\0';
    TIFFOpenOptions *options = TIFFOpenOptionsAlloc();
    if (!options) {
        pp_error(error, "There is too little memory to open the TIFF.");
        return NULL;
    }
    TIFFOpenOptionsSetMaxSingleMemAlloc(options, (tmsize_t)max_image_bytes);
    TIFFOpenOptionsSetErrorHandlerExtR(options, tiff_error, error);
    TIFFOpenOptionsSetWarningHandlerExtR(options, tiff_error, error);
    TIFF *tiff = TIFFOpenExt(path, "rm", options);
    TIFFOpenOptionsFree(options);
    if (!tiff) {
        if (!error->message[0])
            pp_error(error, "The TIFF could not be opened.");
        return NULL;
    }

    uint16_t photometric = 0, samples = 0, format = 0, compression = 0;
    uint16_t extra_samples = 0, res_unit = 0;
    uint16_t *sample_types = NULL;
    *target = (PPTarget){0};
    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &target->width);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &target->height);
    TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extra_samples, &sample_types);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &target->bits);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &format);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, planar);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &target->orientation);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &compression);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_RESOLUTIONUNIT, &res_unit);

    if (!TIFFLastDirectory(tiff)) {
        pp_error(error, "Open a TIFF containing a single target image.");
        goto invalid;
    }
    if (photometric != PHOTOMETRIC_RGB || samples != 3 || extra_samples ||
        format != SAMPLEFORMAT_UINT || (target->bits != 8 && target->bits != 16)) {
        pp_error(error, "Use an 8- or 16-bit RGB TIFF without an alpha channel.");
        goto invalid;
    }
    if (*planar != PLANARCONFIG_CONTIG && *planar != PLANARCONFIG_SEPARATE) {
        pp_error(error, "The TIFF channel layout is unsupported.");
        goto invalid;
    }
    if (!target->width || !target->height ||
        (uint64_t)target->width * target->height >
            max_image_bytes / (3 * (target->bits / 8))) {
        pp_error(error, "The TIFF dimensions are invalid or exceed the 384 MiB image limit.");
        goto invalid;
    }
    if (target->orientation < ORIENTATION_TOPLEFT ||
        target->orientation > ORIENTATION_LEFTBOT) {
        pp_error(error, "The TIFF orientation is invalid.");
        goto invalid;
    }
    switch (compression) {
    case COMPRESSION_NONE:
    case COMPRESSION_LZW:
    case COMPRESSION_PACKBITS:
    case COMPRESSION_ADOBE_DEFLATE:
    case COMPRESSION_DEFLATE:
        break;
    default:
        pp_error(error, "Use TIFF compression None, LZW, PackBits, or ZIP.");
        goto invalid;
    }

    float dpi = 0;
    double inches = res_unit == RESUNIT_CENTIMETER ? 2.54 : 1.0;
    if (res_unit == RESUNIT_INCH || res_unit == RESUNIT_CENTIMETER) {
        if (TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &dpi) && isfinite(dpi) && dpi > 0)
            target->x_ppi = dpi * inches;
        if (TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &dpi) && isfinite(dpi) && dpi > 0)
            target->y_ppi = dpi * inches;
    }
    uint32_t profile_length = 0;
    void *profile = NULL;
    target->embedded_profile = TIFFGetField(tiff, TIFFTAG_ICCPROFILE,
                                            &profile_length, &profile) != 0;
    return tiff;

invalid:
    TIFFClose(tiff);
    return NULL;
}

bool pp_read_target(const char *path, PPTarget *target, PPError *error)
{
    uint16_t planar;
    TIFF *tiff = open_target(path, target, &planar, error);
    if (!tiff)
        return false;
    TIFFClose(tiff);
    return true;
}

bool pp_layout(PPTarget target, PPPaper paper, bool landscape,
               PPLayout *layout, PPError *error)
{
    if (!(target.x_ppi > 0 && target.y_ppi > 0 &&
          isfinite(target.x_ppi) && isfinite(target.y_ppi)))
        return pp_error(error, "Enter the TIFF's horizontal and vertical resolution in PPI.");

    if (!isfinite(paper.width) || !isfinite(paper.height) ||
        !(paper.width >= 3 && paper.height >= 3 && paper.width <= 14400 && paper.height <= 14400 &&
          paper.left >= 0 && paper.bottom >= 0 &&
          paper.right <= paper.width && paper.top <= paper.height &&
          paper.right > paper.left && paper.top > paper.bottom))
        return pp_error(error, "The driver did not report a valid printable area for this paper.");

    double width = 72.0 * target.width / target.x_ppi;
    double height = 72.0 * target.height / target.y_ppi;
    if (width < 0.001 || height < 0.001)
        return pp_error(error, "The target is too small at the specified resolution.");
    bool rotated = target.orientation >= ORIENTATION_LEFTTOP;
    *layout = (PPLayout){
        .width = landscape ? paper.height : paper.width,
        .height = landscape ? paper.width : paper.height,
        .left = landscape ? paper.bottom : paper.left,
        .bottom = landscape ? paper.width - paper.right : paper.bottom,
        .right = landscape ? paper.top : paper.right,
        .top = landscape ? paper.width - paper.left : paper.top,
        .image_width = rotated ? height : width,
        .image_height = rotated ? width : height,
        .landscape = landscape,
    };
    layout->x = (layout->left + layout->right - layout->image_width) / 2.0;
    layout->y = (layout->bottom + layout->top - layout->image_height) / 2.0;

    if (layout->image_width > layout->right - layout->left + 0.01 ||
        layout->image_height > layout->top - layout->bottom + 0.01)
        return pp_error(error,
                        "The %.2f × %.2f in target exceeds the %.2f × %.2f in printable area. "
                        "Select larger paper or change the orientation.",
                        layout->image_width / 72, layout->image_height / 72,
                        (layout->right - layout->left) / 72, (layout->top - layout->bottom) / 72);
    return true;
}

static void copy_row(uint8_t *output, const uint8_t *source, size_t width,
                     size_t sample_bytes, uint16_t planar, uint16_t sample)
{
    if (planar == PLANARCONFIG_CONTIG) {
        memcpy(output, source, width * 3 * sample_bytes);
        return;
    }
    output += sample * sample_bytes;
    for (size_t x = 0; x < width; x++) {
        memcpy(output, source, sample_bytes);
        output += 3 * sample_bytes;
        source += sample_bytes;
    }
}

/* The TIFF scanline interface decodes storage without interpreting ICC or RGB. */
static bool read_strips(TIFF *tiff, PPTarget target, uint16_t planar, uint8_t *pixels)
{
    size_t sample_bytes = target.bits / 8;
    size_t row_bytes = target.width * 3 * sample_bytes;
    size_t scanline = planar == PLANARCONFIG_CONTIG ? row_bytes : row_bytes / 3;
    if (TIFFScanlineSize64(tiff) != scanline)
        return false;
    uint8_t *plane = planar == PLANARCONFIG_SEPARATE ? malloc(scanline) : NULL;
    if (planar == PLANARCONFIG_SEPARATE && !plane)
        return false;

    bool ok = true;
    uint16_t planes = plane ? 3 : 1;
    for (uint16_t sample = 0; sample < planes && ok; sample++) {
        for (uint32_t row = 0; row < target.height; row++) {
            uint8_t *output = pixels + row * row_bytes;
            if (TIFFReadScanline(tiff, plane ? plane : output, row, sample) < 0) {
                ok = false;
                break;
            }
            if (plane)
                copy_row(output, plane, target.width, sample_bytes, planar, sample);
        }
    }
    free(plane);
    return ok;
}

static bool read_tiles(TIFF *tiff, PPTarget target, uint16_t planar, uint8_t *pixels)
{
    uint32_t width = 0, height = 0;
    TIFFGetField(tiff, TIFFTAG_TILEWIDTH, &width);
    TIFFGetField(tiff, TIFFTAG_TILELENGTH, &height);
    size_t sample_bytes = target.bits / 8;
    size_t row_bytes = target.width * 3 * sample_bytes;
    uint16_t planes = planar == PLANARCONFIG_CONTIG ? 1 : 3;
    uint64_t tile_row = (uint64_t)width * 3 * sample_bytes / planes;
    uint64_t size = TIFFTileSize64(tiff);
    if (!width || !height || !size || size > max_image_bytes ||
        height > size / tile_row || size != tile_row * height)
        return false;
    uint8_t *tile = malloc((size_t)size);
    if (!tile)
        return false;

    bool ok = true;
    for (uint32_t y = 0; y < target.height && ok; ) {
        uint32_t rows = height < target.height - y ? height : target.height - y;
        for (uint32_t x = 0; x < target.width && ok; ) {
            uint32_t columns = width < target.width - x ? width : target.width - x;
            for (uint16_t sample = 0; sample < planes; sample++) {
                if (TIFFReadTile(tiff, tile, x, y, 0, sample) != (tmsize_t)size) {
                    ok = false;
                    break;
                }
                for (uint32_t row = 0; row < rows; row++) {
                    uint8_t *output = pixels + (y + row) * row_bytes + x * 3 * sample_bytes;
                    copy_row(output, tile + row * tile_row, columns, sample_bytes, planar, sample);
                }
            }
            x += columns;
        }
        y += rows;
    }
    free(tile);
    return ok;
}

static bool compress_pixels(FILE *file, uint8_t *pixels, size_t size)
{
    z_stream stream = {0};
    if (deflateInit(&stream, Z_DEFAULT_COMPRESSION) != Z_OK)
        return false;

    uint8_t output[64 * 1024];
    stream.next_in = pixels;
    stream.avail_in = (uInt)size;
    int status;
    do {
        stream.next_out = output;
        stream.avail_out = (uInt)sizeof(output);
        status = deflate(&stream, Z_FINISH);
        size_t written = sizeof(output) - stream.avail_out;
        if (fwrite(output, 1, written, file) != written) {
            status = Z_ERRNO;
            break;
        }
    } while (status == Z_OK);
    deflateEnd(&stream);
    return status == Z_STREAM_END;
}

static void begin_object(FILE *file, off_t *offsets, int number)
{
    offsets[number] = ftello(file);
    fprintf(file, "%d 0 obj\n", number);
}

static bool write_pdf(FILE *file, PPTarget target, PPPaper paper, PPLayout layout,
                      uint8_t *pixels, size_t size, PPError *error)
{
    /* Map TIFF orientation into page geometry without rotating the sample buffer. */
    static const int transform[][6] = {
        {1, 0, 0, 1, 0, 0}, {-1, 0, 0, 1, 1, 0}, {-1, 0, 0, -1, 1, 1},
        {1, 0, 0, -1, 0, 1}, {0, -1, -1, 0, 1, 1}, {0, -1, 1, 0, 0, 1},
        {0, 1, 1, 0, 0, 0}, {0, 1, -1, 0, 1, 0},
    };
    const int *m = transform[target.orientation - 1];
    char contents[512];
    int count = 0;
    if (layout.landscape)
        count = snprintf(contents, sizeof(contents), "q\n0 1 -1 0 %.6f 0 cm\n", paper.width);
    else
        count = snprintf(contents, sizeof(contents), "q\n");
    count += snprintf(contents + count, sizeof(contents) - (size_t)count,
                      "%.6f %.6f %.6f %.6f %.6f %.6f cm\n/Chart Do\nQ\n",
                      m[0] * layout.image_width, m[1] * layout.image_height,
                      m[2] * layout.image_width, m[3] * layout.image_height,
                      layout.x + m[4] * layout.image_width,
                      layout.y + m[5] * layout.image_height);

    off_t offsets[7] = {0};
    fputs("%PDF-1.5\n%\xE2\xE3\xCF\xD3\n", file);
    begin_object(file, offsets, 1);
    fputs("<< /Type /Catalog /Pages 2 0 R /ViewerPreferences << /PrintScaling /None >> >>\nendobj\n", file);
    begin_object(file, offsets, 2);
    fputs("<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n", file);
    begin_object(file, offsets, 3);
    fprintf(file, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.6f %.6f]\n"
                  "   /Resources << /XObject << /Chart 5 0 R >> >> /Contents 4 0 R >>\nendobj\n",
            paper.width, paper.height);
    begin_object(file, offsets, 4);
    fprintf(file, "<< /Length %d >>\nstream\n%sendstream\nendobj\n", count, contents);
    begin_object(file, offsets, 5);
    fprintf(file, "<< /Type /XObject /Subtype /Image /ColorSpace /DeviceRGB\n"
                  "   /Width %" PRIu32 " /Height %" PRIu32 " /BitsPerComponent %u\n"
                  "   /Interpolate false /Filter /FlateDecode /Length 6 0 R >>\nstream\n",
            target.width, target.height, (unsigned)target.bits);
    off_t start = ftello(file);
    if (start < 0 || !compress_pixels(file, pixels, size))
        return pp_error(error, "The PDF image stream could not be written.");
    off_t end = ftello(file);
    if (end < start)
        return pp_error(error, "The PDF image stream length could not be written.");
    fputs("\nendstream\nendobj\n", file);
    begin_object(file, offsets, 6);
    fprintf(file, "%jd\nendobj\n", (intmax_t)(end - start));

    off_t xref = ftello(file);
    fputs("xref\n0 7\n0000000000 65535 f \n", file);
    for (int n = 1; n < 7; n++)
        fprintf(file, "%010jd 00000 n \n", (intmax_t)offsets[n]);
    fprintf(file, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%jd\n%%%%EOF\n", (intmax_t)xref);
    if (fflush(file) || ferror(file))
        return pp_error(error, "The PDF could not be written. %s", strerror(errno));
    return true;
}

bool pp_write_pdf(FILE *file, const char *path, double x_ppi, double y_ppi,
                  PPPaper paper, bool landscape, PPError *error)
{
    PPTarget target;
    uint16_t planar;
    TIFF *tiff = open_target(path, &target, &planar, error);
    if (!tiff)
        return false;
    if (x_ppi > 0)
        target.x_ppi = x_ppi;
    if (y_ppi > 0)
        target.y_ppi = y_ppi;
    PPLayout layout;
    if (!pp_layout(target, paper, landscape, &layout, error)) {
        TIFFClose(tiff);
        return false;
    }

    size_t size = (size_t)target.width * target.height * 3 * (target.bits / 8);
    uint8_t *pixels = malloc(size);
    if (!pixels) {
        TIFFClose(tiff);
        return pp_error(error, "There is too little memory to decode this TIFF.");
    }
    error->message[0] = '\0';
    bool ok = TIFFIsTiled(tiff) ? read_tiles(tiff, target, planar, pixels) :
                                 read_strips(tiff, target, planar, pixels);
    TIFFClose(tiff);
    if (!ok) {
        free(pixels);
        if (!error->message[0])
            pp_error(error, "The TIFF pixel data could not be decoded.");
        return false;
    }

    /* libtiff decodes to host byte order. The PDF image stores samples big-endian. */
    const uint16_t endian = 1;
    if (target.bits == 16 && *(const uint8_t *)&endian)
        TIFFSwabArrayOfShort((uint16_t *)pixels, (tmsize_t)(size / 2));

    locale_t numeric = newlocale(LC_NUMERIC_MASK, "C", NULL);
    if (!numeric) {
        free(pixels);
        return pp_error(error, "The PDF numeric locale could not be prepared.");
    }
    locale_t previous = uselocale(numeric);
    ok = write_pdf(file, target, paper, layout, pixels, size, error);
    uselocale(previous);
    freelocale(numeric);
    free(pixels);
    return ok;
}
