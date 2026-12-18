# OpenJBOD Tank

Tank is a piece of embedded software for the [OpenJBOD RP2040](https://github.com/OpenJBOD/rp2040) controller. The software allows the user to:
- Remotely switch the JBOD power supply on or off
- View the chassis environment status (Fan speeds, temperature, etc)
- Configure an adjustable fan curve
- Create new users for remote management
- Configure custom hostnames and static network addresses

Tank supports both HTTP and HTTPS (albeit HTTPS is a bit slower, at the time of writing, but generally stable.)

The name **Tank** is a reference to Oracle/Sun documentation for ZFS naming example storage pools 'tank'.

## Development Environment Setup

The Tank firmware is built on the Zephyr RTOS. The steps below describe how to create a local development environment on an Ubuntu/Debian host. Equivalent packages exist for other Linux distributions; Windows and macOS users can adapt the instructions using Zephyr's official host setup guide. This assumes you do not have any pre-requisites installed.

If you already have West installed and are familiar with Zephyr, you can adjust this to match your existing workflow.

### 1. Install Host Prerequisites

```bash
sudo apt update
sudo apt install --no-install-recommends \
  build-essential cmake ninja-build gperf ccache dfu-util device-tree-compiler \
  wget git python3-dev python3-tk xz-utils file make gcc \ 
  gcc-multilib g++-multilib libsdl2-dev libmagic1
```

(If working on ARM64/AArch64, omit `gcc-multilib` and `g++-multilib`.)

### 2. Install West, West SDK, and clone Tank

```bash
# Create a Python venv
python3 -m venv venv
source venv/bin/activate

# Install West
pip install west

# Clone Tank and establish a Zephyr workspace
west init -m https://github.com/openjbod/tank --mr main tank-workspace

# Fetch dependencies and install the West SDK
cd tank-workspace
west update
west packages pip --install
pip install imgtool # imgtool is required for signing the firmware image later.
west sdk install -t arm-zephyr-eabi
```

### 3. Build Tank

```bash
# Build the bootloader and firmware
west build -s tank -b rpi_pico/rp2040/mcuboot --sysbuild

# Merge the bootloader and the signed firmware
python zephyr/scripts/build/mergehex.py -o build/tank-full.hex \
  build/mcuboot/zephyr/zephyr.hex build/tank/zephyr/zephyr.signed.hex

# Convert to the final flashable file
python zephyr/scripts/build/uf2conv.py build/tank-full.hex \
  -f RP2040 -c -o build/tank-full.uf2
```

The resulting firmware image is produced in `build/tank-full.uf2`. Drag-and-drop the UF2 onto a mounted RP2040 boot volume, flash it using `picotool`, or use any other preferred workflow.

#### 3a. Custom Signing Keys

The above approach uses the default signing key included in MCUboot.

If you wish to roll your own updates to Tank, you may benefit from setting your own signing key. This can be done by invoking the build process with: 
```bash
west build -s tank -b rpi_pico/rp2040/mcuboot --sysbuild -- -DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE=\"/path/to/key.pem\"
```
You can also refer to our [CI Build](https://github.com/OpenJBOD/tank/blob/main/.github/workflows/build.yml) which shows how we do this in GitHub Actions.

Boards as shipped trust the project's release signing key, which is kept private on purpose. To run your own OTA builds, flash the full `.uf2` from your build (`build/tank-full.uf2`). This replaces the bootloader with one that trusts the default MCUboot key, or your own key if you set one as above.

Before flashing, you can back up the whole flash, settings included:
```bash
# Back up
picotool save -a backup.bin
# Flash
picotool load -v -x build/tank-full.uf2
```
Keep the backup private, as it holds your settings. To restore the release bootloader, reflash the full `.uf2` from an MCUboot-enabled release.

### 4. (Optional) Clean and Rebuild

```bash
west build -t pristine
west build -s tank -b rpi_pico/rp2040/mcuboot --sysbuild
```

### Tests

The host-side test suite runs without hardware. See [tests/README.md](tests/README.md).