# LayerPatches

LayerPatches installs LayeredFS patches on a 3DS running Luma3DS. Copy a single zip to the SD card, or download a package from the online catalogue, and the app checks it and installs it in `sd:/luma/titles/<title ID>/`.

## Requirements

A 3DS with Luma3DS (13.5 minimal) and "Enable game patching" turned on (hold SELECT while powering on). 

## Installation

Download the latest release, then either:

- install `LayerPatches.cia` with FBI
- copy `LayerPatches.3dsx` to `sd:/3ds/` and start it from Homebrew Launcher.

To install the CIA directly from your 3DS, open FBI, choose Remote Install, then Scan QR Code, and scan this code. It always downloads the latest release.

<p align="center"><img src="qr-cia.png" alt="QR code to install LayerPatches.cia with FBI" width="200"></p>

## Usage

- Put patch packages (`.zip`) in `sd:/layerpatches/`. With Wi-Fi on, the packages of the online catalogue are listed too.
- Select a package and press A to install, update, verify or uninstall it. X shows its README. It will take some time.
- The patches of a game can be turned off and on again without deleting anything.

The online catalogue is signed, and every download is checked against its size and SHA-256 before it is installed. If you have an error, please check your game version, and report an issue here.

## License

See [LICENSE](LICENSE). The licences of the libraries LayerPatches uses are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).
