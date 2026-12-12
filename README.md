# S4 MK1 Silicon

Use the original **Traktor Kontrol S4 MK1** with **Traktor Pro 4** on Apple Silicon. You get Traktor’s native controls and LEDs, stereo Master through the S4’s RCA outputs and a separate headphone mix. No MIDI mapping or changes to Mac startup security are required.

This is an unofficial project tested on one Mac with macOS 27.2.1, Traktor Pro 4.5.0 build 7 and NIHardwareAgent 2.8.2. Playback is fixed at 44.1 kHz. Audio inputs are unsupported. Try a full session before relying on it live.

## Install

1. Install Traktor Pro 4 through Native Access. If you don’t have NIHardwareAgent, install **Controller Editor 2.8.2 for macOS** from [Native Instruments](https://support.native-instruments.com/support/solutions/articles/69000882238-native-instruments-drivers-other-files).
2. Install Apple’s Command Line Tools with `xcode-select --install` if needed.
3. Download or clone this project and keep it somewhere permanent. Quit Traktor and other audio apps. Open Terminal in the project folder and run

   ```sh
   ./build.sh install
   ```

Enter your Mac administrator password when prompted. Installation restarts Core Audio, briefly interrupting sound across the Mac. Use a single-user Mac. The audio service runs under the account that installed it.

## Play

1. Connect the S4 over USB and turn it on. Start with the volume low.
2. Open **S4 MK1 Silicon** inside `build/`. It connects the controller and opens Traktor. Keep the app beside the `agent/` folder. Drag the app to the Dock for quick access.
3. In **Preferences → Audio Setup**, choose **Traktor Kontrol S4 MK1**.
4. In **Output Routing**, choose **Internal**, leave both **Mono** boxes off and set these channels.

| Output  | Left         | Right        |
| ------- | ------------ | ------------ |
| Master  | 1 · Master L | 2 · Master R |
| Monitor | 3 · Phones L | 4 · Phones R |

Leave **Output Record** disconnected. For headphone cue, press **CUE** on a channel and turn **CUE MIX** toward **CUE**.

Quit Traktor with **⌘Q** to end the session. Next time, open **S4 MK1 Silicon** again.

## Troubleshooting

- **Traktor opens but the controls don’t respond.** Quit Traktor, Controller Editor and any other S4 bridge. Start from **S4 MK1 Silicon** so the controller connects first.
- **The S4 doesn’t respond over USB.** Unplug USB, switch off the S4 for five seconds, reconnect USB, switch it on and click **Retry**.
- **The S4 is listed but silent.** Check that the launcher is running and both output pairs match the table. macOS lists the driver even when the controller is disconnected.

## Update or remove

Quit Traktor and other audio apps first. From the project folder, run `./build.sh update` after downloading newer source files, or `./build.sh remove` to uninstall the driver and service. Both commands restart Core Audio. After removal you can delete the project folder.

## What gets installed

- The launcher and a locally signed copy of NIHardwareAgent stay in `build/`. The original NI installation stays intact. Keep this folder private.
- The Core Audio driver lives at `/Library/Audio/Plug-Ins/HAL/S4MK1.driver`. macOS may keep the driver loaded between sessions.
- The on-demand service uses `/Library/LaunchDaemons/org.s4mk1.playback.plist`. It exits when the last audio client disconnects.

To build without installing, run `./build.sh`. To check prerequisites, run `./build.sh check`.

## Tests

Run `./build.sh test` on an Apple Silicon Mac with Command Line Tools. The tests cover controller reports, USB playback, audio buffering, Core Audio routing and the launcher handshake. They use simulated data and need no S4, NI software or installed driver.

[GPL-2.0-or-later](LICENSE)
