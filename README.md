# Profiling Print

Print RGB TIFF test charts at actual size with color adjustment turned off, so you can measure them to build a custom ICC printer profile. Profiling Print is an independent macOS alternative to the **Adobe Color Printer Utility** (ACPU). Adobe lists ACPU as unsupported on macOS Catalina 10.15 and later. [Adobe’s compatibility note](https://helpx.adobe.com/photoshop/kb/no-color-management-option-missing.html)

macOS’s built-in **ColorSync Utility** is enough to print profiling targets when **Print as Color Target** is available for your chart and printer. Open the target in ColorSync Utility, choose **File → Print**, then select **Print as Color Target** from the **Color** menu in the ColorSync Utility section. Check that the chart prints at its specified dimensions. Profiling Print adds actual-size layout checks, a PPI override, and command-line printing for repeatable jobs. [Apple’s guide to printing color targets](https://support.apple.com/en-ie/guide/colorsync-utility/csync4a8f2e5/mac)

![Profiling Print on macOS previewing a four-inch test chart with an Epson demo queue and No Color Adjustment selected](docs/profiling-print.jpg)

## Download and open

1. From the [latest GitHub release](https://github.com/jasonchuanet/profiling-print/releases/latest), download the macOS ZIP under **Assets**.
2. Unzip the download and move **Profiling Print.app** to **Applications**. The ZIP includes both Apple silicon and Intel builds in one app. Homebrew and Xcode are unnecessary to run it.
3. Open the app. It is ad-hoc signed and has no Apple notarization. If macOS blocks the first launch and you trust the download, choose **Open Anyway** in **System Settings → Privacy & Security**. On Catalina, use **System Preferences → Security & Privacy → General**. [Apple’s instructions](https://support.apple.com/en-us/102445)

The app is built for Apple silicon on macOS 11 or later and Intel on macOS 10.15 or later. The app launched and generated printer data on an Apple silicon Mac running macOS 27.3. Check the printer requirements below before downloading.

<details>
<summary>Re-sign the app locally</summary>

The download already has an ad-hoc signature. You can replace it locally with `codesign` after moving the app to `/Applications`.

```sh
app='/Applications/Profiling Print.app'
codesign --force --sign - "$app/Contents/MacOS/profiling-print"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
```

An ad-hoc signature does not provide notarization. macOS may still require **Open Anyway**.

</details>

## Will it work with my printer?

| Printer setup | What to expect |
| --- | --- |
| **Epson ET-8550 with Epson’s macOS driver 13.50** | Tested on macOS using a local capture queue. The driver generated Epson printer data with **Off (No Color Adjustment)** selected. No physical target was printed or measured. [Epson driver downloads](https://epson.com/Support/Printers/All-In-Ones/ET-Series/Epson-ET-8550/s/SPT_C11CJ21201) |
| **Other manufacturer drivers** | Support depends on the installed queue. It must expose paper size, media type, and an explicit way to disable color correction in its driver description (PPD). Other printer models have yet to be verified. |
| **AirPrint and generic queues** | These often omit the manufacturer’s color adjustment control. If Profiling Print shows **Unavailable** under **Color Adjustment**, it will block printing. |

For Epson, install the manufacturer’s driver for your model, then add the printer in **Printers & Scanners** and select the Epson driver in the **Use** menu. If your current queue uses AirPrint, add a separate queue with the Epson driver and select it in Profiling Print. [Apple’s printer setup guide](https://support.apple.com/guide/mac-help/add-and-manage-printers-mh14004/mac) · [Epson’s color adjustment options](https://files.support.epson.com/docid/cpd5/cpd59879/source/printers/source/printing_software/mac_fy13/references/color_management_options_mac_fy13.html)

## Print a profiling target

1. Open or drop a single-image RGB TIFF. The app supports unsigned 8- and 16-bit samples without an alpha channel, including uncompressed, LZW, PackBits, and ZIP TIFFs.
2. Check the target size in the preview. The app uses the TIFF’s resolution metadata. If that is missing or incorrect, enter the chart’s intended PPI.
3. Choose the printer, paper size and orientation, media type, quality, and paper feed. On some Epson drivers, specialty feeds appear as variants in the paper-size menu.
4. Confirm **Off (No Color Adjustment)**, then click **Print Target**. The app centers one copy in the printable area. It blocks borderless modes and targets that are too large to fit at actual size.
5. Record the printer, media, and quality settings so you can use the same setup with the resulting profile.

Profiling Print ignores embedded ICC profiles and preserves the TIFF’s RGB values and bit depth in an untagged PDF. It sends that PDF without scaling and asks macOS to bypass ColorSync. The printer driver still rasterizes the job. In the ET-8550 tests, sampled RGB values matched through Apple’s rasterizer, and the Epson driver produced output for the local capture queue.

## How this app was made

OpenAI Codex, an AI coding agent, wrote and updated the app and its documentation. Codex built the app and tested its macOS print path on the maintainer’s Mac using local file capture.

## License

Profiling Print is licensed under the [GNU General Public License, version 3](LICENSE). Each release includes a source archive for that version. LibTIFF is distributed under its own license, included in the app bundle.

<details>
<summary>Build from source and use the command line</summary>

On macOS, install Apple’s Command Line Tools and use Homebrew to install the build dependencies.

```sh
brew install libtiff pkgconf
make mac check
open "build/Profiling Print.app"
```

Use `make release` to build the standalone universal ZIP. The release uses a static build of LibTIFF and includes its license notices.

The command-line utility is also included in the app at `Contents/MacOS/profiling-print`. On Debian or Ubuntu with CUPS 2.x and LibTIFF 4.5 or later, install `build-essential pkg-config libtiff-dev libcups2-dev libcupsimage2-dev zlib1g-dev`, then run `make`.

```sh
build/profiling-print printers
build/profiling-print options YOUR_QUEUE
build/profiling-print inspect target.tif
build/profiling-print pdf --paper a4 --ppi 300 target.tif target.pdf
```

`inspect` and `pdf` work without submitting a print job. Run `build/profiling-print --help` for the CLI print options.

</details>
