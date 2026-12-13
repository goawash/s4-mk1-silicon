# S4 MK1 Silicon

![S4 MK1 Silicon connects the Kontrol S4 MK1 to Traktor Pro 4 on an Apple Silicon Mac through a control shim and an audio driver.](.github/banner.png)

Use the original **Traktor Kontrol S4 MK1** with **Traktor Pro 4** on an Apple Silicon Mac. **S4 MK1 Launcher** connects the controller before opening Traktor. You get native controls and LEDs, stereo Master through the RCA outputs and a separate headphone mix. No MIDI mapping or changes to Mac startup security are needed.

This unofficial project targets single-user Macs. Playback is fixed at 44.1 kHz. Audio inputs are unsupported.

## How it works

Traktor still knows what every S4 button, fader and jog wheel does. The missing piece on Apple Silicon is the original MK1 driver. Without it, Traktor can’t talk to the controller or send sound to its outputs.

S4 MK1 Silicon adds two components to restore that connection.

- **Controls and LEDs.** Traktor talks to a Native Instruments helper called NIHardwareAgent. The **control shim** is a USB bridge between that helper and the S4. It runs inside a separate copy of the helper, leaving the original installation untouched. Move a fader and the bridge passes its position to Traktor. Press CUE and Traktor can light the button. You keep the built-in S4 mapping.
- **Sound.** Our audio driver makes the S4 appear in Traktor’s **Audio Setup**. It takes the Master and Monitor mixes from macOS Core Audio and passes them to the same USB bridge. The S4 plays Master through the RCA outputs and Monitor through the headphones.

```mermaid
flowchart TD
    T("Traktor Pro")
    T <--> N("NIHardwareAgent")
    T --> C("Core Audio")

    subgraph Drivers["Our drivers"]
        S("Control shim")
        D("Audio driver")
    end

    N <--> S
    C --> D
    S <-->|Controls and LEDs| H("Kontrol S4 MK1")
    D -->|Master and Monitor| H

    classDef stock fill:#f1f5f9,stroke:#94a3b8,color:#1e293b
    classDef added fill:#1d4ed8,stroke:#2563eb,color:#fff
    class T,N,C,H stock
    class S,D added
    style Drivers fill:transparent,stroke:#3b82f6,stroke-width:2px
```

### Why open S4 MK1 Launcher first?

Traktor looks for the S4 when it starts. **S4 MK1 Launcher** starts NIHardwareAgent with our USB bridge loaded, waits for the S4 and audio driver to connect, then opens Traktor. If you open Traktor directly, you may still see the S4 in Audio Setup even though the bridge isn’t running.

When you quit Traktor with **⌘Q**, the launcher stops the helper and exits.

## Install

1. If you already have **Traktor Pro 4**, keep your installed version. Otherwise, install it through Native Access.
2. Download and unzip this project. Keep the project folder for updates and removal.
3. Quit Traktor and other audio apps. Installation briefly interrupts sound across the Mac.
4. Open **Terminal**, type `cd` followed by a space, drag the project folder into the window and press Return. Then run

   ```sh
   ./build.sh
   ```

5. The script checks your Mac and offers to install the driver. **Type `y` and press Return to install.** Pressing Return alone builds the app locally and leaves system audio unchanged.
6. When prompted, enter your Mac administrator password and press Return. Terminal hides the characters as you type.

If a check stops setup, follow the message and run `./build.sh` again from the same folder.

| Message                                    | What to do                                                                                                                                                                                                                                   |
| ------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Missing Apple build tools                  | Run `xcode-select --install` and finish the installer.                                                                                                                                                                                       |
| NIHardwareAgent is missing                 | Install **Controller Editor for macOS** from [Native Instruments](https://support.native-instruments.com/support/solutions/articles/69000882238-native-instruments-drivers-other-files). The 2.8.2 installer is a known source of the agent. |
| S4 offline                                 | Continue setup. Connect the controller when you’re ready to play.                                                                                                                                                                            |
| Permission denied when starting the script | Run `sh build.sh` from the project folder.                                                                                                                                                                                                   |

## Play

After setup, drag **S4 MK1 Launcher.app** from `build/` into **Applications**. You can pin it to the Dock.

Connect the S4, switch it on and start with the volume low. With Traktor closed, open **S4 MK1 Launcher**.

On first launch, the app checks for NIHardwareAgent on your Mac. If it’s missing, click **Open NI Downloads**, install Controller Editor for macOS and reopen the launcher. No Native Instruments software is bundled with this project.

In Traktor, open **Preferences → Audio Setup** and choose **Traktor Kontrol S4 MK1**. Under **Output Routing**, choose **Internal**, leave both **Mono** boxes off and set the following outputs.

| Output  | Left         | Right        |
| ------- | ------------ | ------------ |
| Master  | 1 · Master L | 2 · Master R |
| Monitor | 3 · Phones L | 4 · Phones R |

Leave **Output Record** disconnected. To check the headphones, press **CUE** on a channel with a track playing, turn **CUE MIX** toward **CUE** and slowly raise the headphone volume.

Quit Traktor with **⌘Q** to end the session. Start each session from **S4 MK1 Launcher**.

## Troubleshooting

- **Traktor opens but the controls don’t respond.** Quit Traktor, Controller Editor and any other S4 bridge. Reopen **S4 MK1 Launcher**.
- **The S4 doesn’t respond over USB.** Unplug USB, switch off the S4 for five seconds, reconnect USB, switch it on and click **Retry**.
- **The S4 is listed but silent.** macOS lists the driver even when the controller is offline. Check that you started from the launcher and that both channel pairs match the table.
- **Setup says the driver is already installed.** For everyday use, open the launcher. To replace the driver, follow the update steps below.

## Compatibility

You can try your installed versions without downgrading. We tested one Mac running macOS 27.2.1, Traktor Pro 4.5.0 build 7 and NIHardwareAgent 2.8.2. Other combinations are unverified.

- **After a Traktor update**, open S4 MK1 Launcher as usual. If it warns about an untested version, choose **Launch Anyway** to try it. Check the faders, LEDs, Master and headphone cue before playing live.
- **After an NIHardwareAgent update**, the launcher automatically refreshes its private copy the next time you open it. No rebuild is needed.

## Update or remove

Quit Traktor and other audio apps first. Both operations restart Core Audio.

- **Update** — Open Terminal in the new project folder and run `./build.sh`. Confirm the update with `y`. Replace the launcher in Applications with the new app from `build/`.
- **Remove** — Run `./build.sh remove` from the project folder. Confirm with `y`. Then delete the launcher from Applications and the project folder. To remove the private agent copy and session logs, delete `~/Library/Application Support/S4 MK1 Launcher/`.

## What changes on your Mac

The launcher checks the signature of your installed NIHardwareAgent, copies it to `~/Library/Application Support/S4 MK1 Launcher/` and re-signs only that copy so it can load the USB bridge. The original installation stays intact.

NIHardwareAgent remains subject to the [Native Instruments license](https://www.native-instruments.com/pages/end-user-license-agreement). Use this setup only where your license or applicable law permits it. Keep the local copy private. The project’s GPL covers the project code only.

| System file                                       | Purpose                                                                                                           |
| ------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `/Library/Audio/Plug-Ins/HAL/S4MK1.driver`        | Adds the four-channel audio device. macOS may keep the driver loaded between sessions.                            |
| `/Library/LaunchDaemons/org.s4mk1.playback.plist` | Starts the audio service on demand under the installing account. It exits when the last audio client disconnects. |

## Terminal commands

Run `./build.sh --help` for all commands. Use `./build.sh check` to inspect your setup or `./build.sh build` to build without installing.

Run `./build.sh test` on an Apple Silicon Mac with Command Line Tools. The five offline tests use simulated data for controller reports, USB playback, audio buffering, Core Audio routing and the launcher handshake. They require no S4 or NI software.

## Acknowledgements

We used two community projects as references when designing S4 MK1 Silicon. Thanks to both authors for documenting their approaches.

- [almoretti/s4mk1-revival-macos](https://github.com/almoretti/s4mk1-revival-macos) uses a macOS kernel extension (kext) so Traktor recognizes the S4 and loads its native mapping.
- [Jakobwernr/s4-mk1-bridge](https://github.com/Jakobwernr/s4-mk1-bridge) translates the S4 controls into MIDI and provides a tool to convert an existing Traktor mapping to Generic MIDI.

S4 MK1 Silicon keeps Traktor’s native mapping by running a compatibility layer inside a local copy of NIHardwareAgent. This requires neither a kernel extension nor a separate MIDI mapping.

[GPL-2.0-or-later](LICENSE)
