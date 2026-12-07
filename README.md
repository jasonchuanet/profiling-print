# Profiling Print

Profiling Print is a macOS utility for printing RGB TIFF targets for ICC printer profiling. It sends a one-page, untagged DeviceRGB PDF to the installed print queue and selects the driver's **Off (No Color Adjustment)** mode. The macOS application builds for Intel Macs on macOS 10.15 or later and Apple silicon Macs on macOS 11 or later.

## Print a target

1. Add your printer in **Printers & Scanners**. For Epson, choose the installed Epson driver in the **Use** menu. AirPrint queues often lack the manufacturer's media and color adjustment settings.
2. Open **Profiling Print** and choose or drop in a TIFF. The app uses the file's PPI to determine its physical size. Enter the intended resolution if the TIFF lacks it.
3. Select the printer, paper size, orientation, media type, and quality where the driver offers it. For some Epson models, fine-art and other specialty feeds appear as paper-size variants.
4. Check that **Color Adjustment** shows **Off (No Color Adjustment)** and click **Print Target**. The app centers the chart in the printable area at the specified size. Keep a record of the media and quality settings for printing with the resulting profile.

The app accepts single-image, unsigned 8- or 16-bit RGB TIFFs without alpha channels. It supports strips and tiles, both channel layouts, and uncompressed, LZW, PackBits, and ZIP TIFFs. It blocks borderless settings and targets that exceed the printable area.

### First launch

Unzip the macOS download, move **Profiling Print.app** to **Applications**, and open it. The bundle is ad-hoc signed. If macOS blocks the first launch, its approval control is **Open Anyway** in **Privacy & Security**. On Catalina, look under **Security & Privacy → General**. A local source build is also available.

## Build from source

On macOS, use Apple's Command Line Tools and Homebrew.

```sh
brew install libtiff pkgconf
make mac
open "build/Profiling Print.app"
```

On Debian or Ubuntu with CUPS 2.x and LibTIFF 4.5 or later, build the command-line utility.

```sh
sudo apt install build-essential pkg-config libtiff-dev libcups2-dev libcupsimage2-dev zlib1g-dev
make
build/profiling-print printers
build/profiling-print options YOUR_QUEUE
build/profiling-print print --printer YOUR_QUEUE --paper Letter --media DRIVER_MEDIA_ID target.tif
```

The CLI also runs on macOS. In the downloaded bundle, it is at `Contents/MacOS/profiling-print`. Use `inspect` to read a target's TIFF metadata and `pdf` to inspect the untagged spool document without submitting a print job.

```sh
build/profiling-print inspect target.tif
build/profiling-print pdf --paper a4 --ppi 300 target.tif target.pdf
make check
```

## Print pipeline and verification

LibTIFF decodes the stored RGB samples. The application ignores the input ICC profile and writes the original channel values and bit depth to a losslessly compressed PDF. The PDF uses the target's PPI and TIFF orientation to position the image. The app submits it directly to CUPS with scaling disabled. The display thumbnail is only used for layout preview.

On macOS the job requests application color matching, which asks the macOS print pipeline to bypass ColorSync. On Linux it requests CUPS filter calibration mode. Both paths require a driver that advertises an explicit way to disable its color correction. Epson InkjetPrinter2 queues use the driver's own media, quality, and No Color Adjustment settings. Printer rasterization, ink separation, and halftoning still occur. [macOS print settings keys](https://github.com/phracker/MacOSX-SDKs/blob/master/MacOSX10.15.sdk/System/Library/Frameworks/ApplicationServices.framework/Versions/A/Frameworks/PrintCore.framework/Versions/A/Headers/PMPrintSettingsKeys.h) · [CUPS calibration mode](https://github.com/OpenPrinting/libcupsfilters/blob/master/cupsfilters/colormanager.c)

Automated checks compare the PDF samples against input samples and exercise size and driver settings. The Mac binaries were cross-built from Linux. Running the app on macOS and measuring a physical print from the chosen driver and media remain the hardware verification steps.
