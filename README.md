<div align="center">

# RatSpeak for the LilyGO T-Deck Pro

**Text your people with no phone service, no internet and no account.**

A pocket radio with a keyboard and a paper-like screen: encrypted messages over LoRa, offline
maps, and where everyone is.

[![Status](https://img.shields.io/badge/status-beta-yellow.svg)](#state-of-the-project)
[![License](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue.svg)](LICENSE)

![Two radios with the map on their screens](docs/images/hero_map_idle.png)

**[See it work](#see-it-work)** &nbsp;·&nbsp; **[Is it for me?](#is-it-for-me)** &nbsp;·&nbsp;
**[Get started](#get-started)** &nbsp;·&nbsp; **[How-to guides](docs/HowTo.md)** &nbsp;·&nbsp;
**[What works with what](docs/Compatibility.md)**

</div>

## What is it?

You and your family go hiking, the storm takes the cell tower down, or you just don't want a
phone in the loop. Each of you carries a [LilyGO T-Deck Pro](https://lilygo.cc/) with this
firmware. The radios find each other and talk directly.

- **Nothing in between.** No phone, no SIM, no account, no server, no monthly fee.
- **Private.** Messages are encrypted from one radio to the other
  ([Reticulum](https://reticulum.network/) / LXMF). Works with Reticulum 1.6 networks too: the
  radios stamp their announces ([details](docs/Compatibility.md#reticulum-16-networks-announce-stamps)).
- **Readable in full sun**, and days on a charge in the energy-saving modes.
- **Free and open.** You can read, change and build all of it.

## See it work

<table>
<tr>
<td align="center" width="33%"><a href="docs/videos/Overview.mp4"><img src="docs/images/overview.gif" width="230" alt="A fast tour of the main screens"></a><br><b>The 90-second tour</b><br><a href="docs/videos/Overview.mp4">video</a></td>
<td align="center" width="33%"><a href="docs/videos/send_message.mp4"><img src="docs/images/gif_message.gif" width="230" alt="Typing and sending a message"></a><br><b>Send a message</b><br>It waits and goes out by itself if they are out of range.<br><a href="docs/videos/send_message.mp4">video</a> · <a href="docs/HowTo.md#send-a-message">how to</a></td>
<td align="center" width="33%"><a href="docs/videos/atlas.mp4"><img src="docs/images/gif_atlas.gif" width="230" alt="The offline map: zoom, find a place, contacts"></a><br><b>Offline maps</b><br>Topo maps from the SD card: places, waypoints, people.<br><a href="docs/videos/atlas.mp4">video</a> · <a href="docs/HowTo.md#open-the-atlas-offline-map">how to</a></td>
</tr>
</table>

<table>
<tr>
<td align="center" width="50%"><a href="docs/videos/MyFam_YourFam.mp4"><img src="docs/images/gif_family.gif" width="380" alt="Two radios: each family makes a group and shares it"></a><br><b>My family, your family</b><br>One message to everyone; swap groups with another family.<br><a href="docs/videos/MyFam_YourFam.mp4">video</a> · <a href="docs/MyFam_YourFam.md">how to</a></td>
<td align="center" width="50%"><a href="docs/videos/Share_your_location.mp4"><img src="docs/images/gif_location.gif" width="380" alt="Two radios: one shares its position, the other sees it on the map"></a><br><b>Share where you are</b><br>Off until you switch it on.<br><a href="docs/videos/Share_your_location.mp4">video</a> · <a href="docs/HowTo.md#share-your-location">how to</a></td>
</tr>
<tr>
<td align="center"><a href="docs/videos/Markers.mp4"><img src="docs/images/gif_markers.gif" width="380" alt="Two radios: a hazard marker is made and sent"></a><br><b>Markers</b><br>"hazard 1.07 km S of you: BRIDGE OUT"<br><a href="docs/videos/Markers.mp4">video</a> · <a href="docs/HowTo.md#markers-items-of-interest">how to</a></td>
<td align="center"><a href="docs/videos/SOS_and_quick_replies.mp4"><img src="docs/images/gif_sos.gif" width="380" alt="Two radios: an SOS with a countdown, an alarm on the other"></a><br><b>SOS and quick replies</b><br>Hold one button 3 seconds. The others sound an alarm.<br><a href="docs/videos/SOS_and_quick_replies.mp4">video</a> · <a href="docs/HowTo.md#sos">how to</a></td>
</tr>
</table>

More: [walkie-talkie](docs/videos/walkie_talkie.mp4) ·
[voice messages](docs/videos/voice_message.mp4) ·
[map layers](docs/videos/Map_layers.mp4) ·
[energy modes](docs/videos/Energy_modes.mp4) ·
[Library and games](docs/videos/Library_and_games.mp4) ·
[password lock](docs/videos/Password_lock_and_unlock.mp4) ·
[set it up from a phone or PC](docs/HowTo.md#set-up-contacts-and-groups-from-a-phone-or-pc) ·
[ATAK over Bluetooth](docs/videos/ATAK_over_Bluetooth.mp4) ·
[all videos](docs/videos)

## Is it for me?

| Good fit | Not (yet) the right thing |
|---|---|
| Families, hikers, hunters, boaters, neighbours who want to text off the grid | You need guaranteed emergency help: use a satellite messenger or PLB. This reaches only your own radios |
| Places with no cell coverage, or when it is down | You want voice calls over long distances: LoRa carries text; live voice needs WiFi range |
| People who like a real keyboard and a screen they can read in the sun | You want a finished product: this is a beta |
| Tinkerers: open source, with a desktop simulator | You own Meshtastic or MeshCore radios: they cannot talk to this ([compatibility](docs/Compatibility.md)) |

**How far does it reach?** It depends on hills, trees and antennas. The
[range test](docs/HowTo.md#range-test) measures it with two radios where you are.

## Get started

You need at least **two** T-Deck Pros, each with its **LoRa antenna attached**, a PC with a USB
cable, and (for maps) a microSD card.

1. **Put it on the radio.** Install [Python 3](https://www.python.org/downloads/), download this
   project (green **Code** button, *Download ZIP*), and in its folder:

   ```bash
   pip install esptool pyserial
   python tools/flash_new_device.py COM7
   ```

   Replace COM7 by your radio's port (Windows: Device Manager, Ports. Linux: `/dev/ttyACM0`).
2. **Answer the setup wizard:** name, time zone, energy mode. Two minutes
   ([video](docs/videos/First_start.mp4)).

   <a href="docs/videos/First_start.mp4"><img src="docs/images/gif_first_start.gif" width="200" alt="The setup wizard"></a>

3. **Meet the other radio.** Both press **M**, **P** (Peers). Pick the other, **Enter**, **2**,
   **Enter**: saved ([video](docs/videos/add_contact.mp4), [steps](docs/HowTo.md#add-a-contact)).
4. **Write.** **I** (Inbox), pick them, type, **Enter**
   ([video](docs/videos/send_message.mp4)).

Stuck? [Troubleshooting](docs/User_Manual.md), or open an
[issue](https://github.com/jharvey/ratspeak-handheld-for-tdeck-pro_2/issues).

> **Just the hardware?** [hal/](hal/README.md) is a stand-alone T-Deck Pro hardware library
> (e-ink, keyboard, touch, battery gauge, charger, buttons, lights) with small examples,
> to copy into other projects without the app.

## Learn more

| I want to | Read |
|---|---|
| do something, step by step | [How-to guides](docs/HowTo.md), each with a video |
| set up my family and another family | [My family and your family](docs/MyFam_YourFam.md) |
| know if it works with my phone, Sideband, ATAK, another radio | [Compatibility](docs/Compatibility.md) |
| know everything it does | [User manual](docs/User_Manual.md) ([PDF](docs/User_Manual.pdf)), and the features below |
| put maps on a card | [Map tools](tools/maptiles/README.md) |
| try it without a radio, or change the code | [Desktop simulator](sim/README.md), [Build and test](#build-and-test) |

<details>
<summary><b>All features, with pictures</b></summary>

| | |
|---|---|
| <img src="docs/images/inbox.png" width="200" alt="Inbox"> | **Messages and contacts.** Chats with delivery status, an Inbox, contact cards you can swap over the air, Peers (every radio heard), announce. Messages also travel over WiFi between units on the same network. |
| <img src="docs/images/atlas_map.png" width="200" alt="Atlas"> | **Atlas: offline topo maps** from the SD card (US topo, Canada, a world overview). Find a place by name, waypoints, a breadcrumb track and "track back", the heading and distance to a contact, arrival alerts. **O** switches map layers (names, contours, woods, hill shading ...) and a radio coverage overlay made by `tools/maptiles/rf_coverage.py` from elevation data. |
| <img src="docs/images/markers.png" width="340" alt="A marker sent from Robin to Sage"> | **Markers (ATAK-style items of interest).** Mark a hazard, camp, water or meet-up with a short note, at the map cross or "200 m east of me", and send it to a contact or a group. The receiver sees *"hazard 1.07 km S of you: BRIDGE OUT"* and a triangle on the map. |
| | **SOS.** Hold the top button 3 s: after a 5 s countdown (any key cancels) the radio sends "SOS! ... needs help." with position and battery to your saved contacts or a group, then a position update every 2 minutes until you hold it again. A radio that gets one sounds a loud alarm, even in quiet hours. Quick replies (**MIC**, **Q**, a digit) send "On my way", "I'm safe" and the like in one key. |
| <img src="docs/images/group_chat.png" width="340" alt="A group chat"> | **Groups.** One message to up to 8 contacts. Share a group so the members have it too; anyone can answer the whole group. |
| | **Status sharing.** Send your position and battery % to a contact or a group, once or automatically (off by default; sends only when you moved 50 m or the battery changed by 5 points, plus a keep-alive). One-time shares also carry Sideband's telemetry field, and incoming telemetry (from Sideband too) puts the sender on the map. |
| | **ATAK feed.** The unit sends itself, its contacts' positions and the markers as Cursor-on-Target, and takes in what ATAK sends: ATAK users (squares) and their markers show on the Atlas. No TAK server needed. Two links to the phone: **WiFi** (multicast 239.2.3.1:6969 on the same network) or **Bluetooth** (paired and encrypted, no network at all, through the small Android app [RatSpeak ATAK bridge](tools/android/atak-bridge/README.md)). *(WiFi: a PC received every event as valid CoT. Bluetooth: simulator and radio side tested. Not yet seen with a real ATAK phone.)* |
| <img src="docs/images/energy_modes.png" width="200" alt="Energy modes"> | **Days on a charge.** Energy modes from Full power to Check-in (LoRa only at set times), standby when idle, a battery gauge with time left, a low-battery notice to a contact. The idle screen shows a splash, your "If found" details, or the map. |
| <img src="docs/images/chess.png" width="200" alt="Chess"> | **And also:** password lock, walkie-talkie and voice messages over WiFi, Home Assistant voice (push-to-talk or a wake word, announcements, opt-in battery / position sensors), quiet hours, a Library of text files on the SD card where you can also write notes (with a frequency quick reference and the NOAA Weather Radio stations nearest you), games (Rat Trap, chess), SD backup and restore, firmware update from the SD card, a two-unit range test, a "Ready for a trip?" check, switch-off for storage with a daily contact window. |
| | **GPS you can see.** A position is used as soon as it is roughly right, with its level (good / fair / rough) and error; the last fix is kept across a restart and the receiver gets back what it learned about the satellites, so fixes come sooner. A live page shows every satellite's signal, and a field log writes a line a minute to the SD card for checking a drive or a walk afterwards. |

</details>

<details>
<summary><b>Hardware, and installing in detail</b></summary>

### Hardware

LilyGO T-Deck Pro: ESP32-S3 with 16 MB flash and PSRAM, 3.1" e-ink (240 x 320), keyboard,
touch screen, SX1262 LoRa (915 MHz builds here), GPS, battery gauge and charger, microSD.
A microSD card is optional for messaging and needed for maps and the Library.

### Install in detail

From a PC with Python 3 and `esptool` (`pip install esptool`), the unit on USB:

```bash
python tools/flash_new_device.py COM7          # a new unit (or --erase: settings, identity and messages are wiped)
python tools/flash_app.py COM7                 # a unit that already runs RatSpeak: the app only, data kept
```

The image is in [`firmware/`](firmware/) (`tdeck_pro_standalone.bin`; the `.txt` beside it
names the source commit and sha256). If a unit does not answer: hold the top side button,
press and release the bottom one, let go, and run the command again. The first start opens
a short setup wizard. After a first flash the battery % is not calibrated: run the battery
once from full until the unit switches itself off, then charge it full again
([manual 2.4](docs/User_Manual.md#24-calibrate-the-battery-once)). Maps go on the SD card: see [tools/maptiles](tools/maptiles/README.md).

</details>

<details>
<summary><b>All documents</b></summary>

| | |
|---|---|
| [docs/User_Manual.md](docs/User_Manual.md) ([PDF](docs/User_Manual.pdf)) | The user manual: install, first start, every feature, Settings reference, troubleshooting, limits |
| [docs/HowTo.md](docs/HowTo.md) | Step-by-step guides, each with a video ([docs/videos](docs/videos)) |
| [docs/Compatibility.md](docs/Compatibility.md) | What works with what: other RatSpeak radios and apps, Sideband, ATAK, phones, hardware |
| [docs/MyFam_YourFam.md](docs/MyFam_YourFam.md) | Two families: a group each, and swap them (with a video) |
| [RatSpeak_TDeck-Pro_Description.md](src/boards/tdeck_Pro/RatSpeak_TDeck-Pro_Description.md) | The full description: every screen, key and setting |
| [docs/sharing_atak_report.md](docs/sharing_atak_report.md) | Status sharing, markers and the ATAK feed: design, tests, open questions |
| [docs/groups_report.md](docs/groups_report.md) | Groups |
| [docs/standby_mode_report.md](docs/standby_mode_report.md) | Standby when idle, the lock button |
| [Stress_test_plan.md](Stress_test_plan.md) | How the firmware is stress tested, and the results |
| [sim/README.md](sim/README.md) | The desktop simulator, which runs the real firmware |
| [docs/videos/Video_Descriptions.txt](docs/videos/Video_Descriptions.txt) | The scripts behind the how-to videos |
| [Future_steps.txt](Future_steps.txt) | Planned work |

</details>

## State of the project

Beta, on five test units and a desktop simulator (28 Nov 2026). The newest features (groups,
status sharing, markers, the ATAK feed) pass their simulator tests; on real radios a marker
and status updates went through, while larger multi-unit runs are still in progress (see
[Stress_test_plan.md](Stress_test_plan.md)). For testing, radios can send their console over
WiFi to a relay (`tools/netcon`), at home or through a phone hotspot. Expect changes in menus
and storage formats.

This is a fork of [Ratspeak Handheld](https://github.com/ratspeak/ratspeak-handheld)
(rsReticulumLite, rsLXMFLite) with a T-Deck Pro board and app of its own.

## Build and test

- **Firmware:** PlatformIO, environment `tdeck_pro_standalone`
  (`pio run -e tdeck_pro_standalone`). On this project's build VM:
  `python tools/vm_build.py --commit` builds it and commits the image to `firmware/`.
- **Simulator** (Windows, Qt 6): runs the unchanged firmware in a window drawn like the
  device, several at once on a simulated LoRa channel. Build and use: [sim/README.md](sim/README.md).
- **Tests:** screen scripts in `sim/scripts/*.txt` and multi-radio tests such as
  `marks_net.py`, `cot_net.py`, `groups_net.py`, `status_net.py`; random-key stress
  `tools/stress/monkey.py`.
- **Videos:** `tools/howto/make_videos.ps1` records every how-to video from
  `sim/scripts/howto/` on the simulator.

The upstream build for the other handhelds (T-Deck Plus, T-Pager, Cardputer Adv,
ThinkNode M9: `make setup DEVICE=tdeck`, `make package`) is still in the tree; see
[Ratspeak Handheld](https://github.com/ratspeak/ratspeak-handheld) for those.

## License

GNU Affero General Public License v3.0 or later. See [LICENSE](LICENSE).
Bundled RNode firmware keeps its [GPLv3 license](vendor/rnode_firmware/LICENSE).
See [Third-party notices](THIRD_PARTY_NOTICES.md) and [CONTRIBUTORS.md](CONTRIBUTORS.md).
