# Compatibility: what works with what

What this firmware (RatSpeak for the T-Deck Pro) works with, feature by feature. Every "yes" says
how far it was checked. If something here does not match what you see, trust the device and tell
us.

| Mark | Meaning |
|---|---|
| **Yes** | works, tried on real devices |
| **Sim** | works in the simulator, or on the radio side only; not yet tried with the real other end |
| **Doc** | should work, from the other side's published documentation or our code; not tried |
| **Part** | some of it, see the note |
| **Text** | arrives as a readable text message only |
| **No** | does not work |

## Reticulum 1.6 networks (announce stamps)

From Reticulum 1.6 on, a node ignores an announce that carries no **stamp** (a small proof of
work) unless it is set up otherwise. This firmware stamps its announces (from 3 December 2026):
each radio finds its stamp once, keeps it, and adds it to every announce from then on. Until it
has one, it announces without (as before), and newer Reticulum nodes (Sideband, NomadNet,
MeshChat on Reticulum 1.6) do not see it.

- **Yes** (checked against Reticulum 1.6.2 over WiFi): a stamped announce is accepted with the
  default settings, the route to the radio is learned, and messages go both ways.
- A radio finds its stamp by itself a little at a time (minutes on USB power, longer on battery),
  or a PC finds it in seconds and gives it to the radio:
  `python3 tools/stamp_for.py <radio name>` on the relay machine. Console `stamp` says where it is.
- Not done yet: stamps on path requests and on links to Reticulum 1.6 nodes that ask for them
  (messages to such a node work once its announce is heard; a message sent over a link may not).
  Upstream RatSpeak Handheld has all of this since its version 2.3.6.

## In short

| Works with | Messages | Contacts | Groups | Location | Markers | Voice |
|---|---|---|---|---|---|---|
| Another **T-Deck Pro** with this firmware | Yes | Yes | Sim | Yes | Yes | Sim |
| **Other RatSpeak radios** (RatSpeak Handheld: T-Deck Plus, T-Pager, Cardputer Adv ...) | Doc | Text | Text | Text | Text | No |
| **RatSpeak app** (phone, PC) | Doc | Text | Text | Text | Text | Doc |
| **Sideband** (phone, PC) | Doc | Text | Text | Sim | Text | Doc |
| **MeshChat**, NomadNet, other LXMF apps | Doc | Text | Text | Text | Text | Doc |
| **ATAK**, WinTAK, iTAK (on a phone or PC beside the radio) | No | No | No | Sim | Sim | No |
| **Meshtastic**, **MeshCore** radios | No | No | No | No | No | No |

**Sharing contacts and groups by pressing Enter is only between T-Deck Pros with this firmware.**
On other RatSpeak devices and apps a shared contact or group arrives as ordinary text ("Contact
card: My Dad" and the address). You can read it and add the address there by hand, but there is
nothing to press. Those devices swap contacts with their own QR cards, which the T-Deck Pro
cannot scan (it has no camera).

## Other RatSpeak and LXMF devices

| Feature | T-Deck Pro (this firmware) | Other RatSpeak radios | RatSpeak app | Sideband | MeshChat, others |
|---|---|---|---|---|---|
| Text messages, end-to-end encrypted | Yes | Doc | Doc | Doc | Doc |
| Delivery status ("delivered") | Yes | Doc | Doc | Doc | Doc |
| Announces: name and address | Yes | Doc | Doc | Doc | Doc |
| Passing on packets for others (relay) | Yes | Doc | Doc | Doc | Doc |
| Contact card (Share) | Yes, Enter saves it | Text | Text | Text | Text |
| Contact as QR code | No | not with this firmware | not with this firmware | not with this firmware | not with this firmware |
| Group message | Sim: one chat for the group | Text: an ordinary message from the sender | Text | Text | Text |
| Their answer to a group message | Sim: to everyone | goes to the sender only | same | same | same |
| Group share and join (MyFam / YourFam) | Sim | Text | Text | Text | Text |
| Location, sent once | Yes: on the map | Text | Text | Sim: also sent as Sideband telemetry | Text |
| Location, automatic updates | Yes | Text | Text | Text | Text |
| Location received from them | Yes: on the map | No | No, unless they send Sideband telemetry | Sim: telemetry goes on the map | No |
| Battery % of a contact | Yes | Text | Text | Sim (telemetry) | Text |
| Markers (hazard, camp, water ...) | Yes | Text | Text | Text | Text |
| SOS | Sim: loud alarm and the map | Text: the words, no alarm | Text | Text | Text |
| Voice message | Sim | No | Doc (Codec2 voice format) | Doc (Codec2, Sideband's format) | Doc |
| Walkie-talkie (live) | Sim: needs WiFi | No | No | No | No |
| Low-battery notice, quick replies, check-in | Yes | Text | Text | Text | Text |

Links that can carry it:

| Link | Other T-Deck Pro | Other RatSpeak radios | RatSpeak app / Sideband / MeshChat |
|---|---|---|---|
| LoRa, 915 MHz | Yes | Doc: same preset ([table](HowTo.md#other-ratspeak-radios-over-lora)) | Doc: through an RNode |
| The same WiFi (Local Network / AutoInterface) | Yes | Doc | Doc |
| Internet hub (TCP) | Doc | Doc | Doc |
| Bluetooth | No | No | No (the T-Deck Pro is not an RNode) |

LoRa presets, step by step: [HowTo: Use with phones and other RatSpeak devices](HowTo.md#use-with-phones-and-other-ratspeak-devices).

## ATAK, WinTAK, iTAK

**Part, not full.** The radio is a source of positions and markers for ATAK and takes in the same
two. It speaks Cursor-on-Target (CoT) as XML, with no TAK server. **Not yet seen with a real ATAK
phone**: a PC received the radio's feed over WiFi as valid CoT, and the rest passes in the
simulator.

| ATAK feature | RatSpeak to ATAK | ATAK to RatSpeak |
|---|---|---|
| My position (this radio) | Sim: friendly ground unit, name, battery | |
| Positions of my RatSpeak contacts | Sim: until an hour old | |
| Positions of ATAK users | | Sim: a square on the map, up to 16 |
| Markers (spots) | Sim: coloured by type | Sim: up to 12 kept |
| Hostile markers | | Sim: becomes a "hazard" marker |
| Remarks on a marker | Sim | Part: the note comes from the callsign ("camp: river camp") |
| Deleting a marker on the other side | No | No |
| GeoChat | No | No |
| Emergency / 911 alert | No | No: an SOS from RatSpeak does not raise ATAK's alert |
| Routes, shapes, drawings, fences | No | No |
| Data packages, images, video | No | No |
| CASEVAC / 9-line, missions | No | No |
| TAK server (login, certificates) | No | No |
| TAK protocol version 1 (protobuf) | No: XML is sent | No: if ATAK switches to protobuf, its events are not understood |
| A map from ATAK | No | No |

| Link to ATAK | Android (ATAK) | iPhone (iTAK) | Windows (WinTAK) |
|---|---|---|---|
| WiFi, multicast 239.2.3.1:6969 | Doc | Doc | Doc: the network must be "Private" |
| Bluetooth, with the RatSpeak ATAK bridge app | Sim: Android 8 or newer | No: there is no iPhone app | No |

How to: [User manual 4.10](User_Manual.md#410-atak-feed).

## Phones, PCs and other things

| Device or service | What works | State |
|---|---|---|
| A phone's WiFi hotspot | the radio joins it like any WiFi (2.4 GHz) | Yes (one phone) |
| Android phone | ATAK bridge app over Bluetooth | Sim |
| iPhone | no app of its own here; the setup page works in its browser | page: not tried |
| Any phone or PC browser over WiFi | setup page: contacts, groups, name, copy to another radio | PC Yes (Chrome, one radio); phones not tried |
| Windows, Mac, Linux PC over USB | flashing, console, SD card as a USB drive | Windows Yes; Mac and Linux Doc |
| Home Assistant | push-to-talk, wake word, announcements, battery and position sensors | see [manual 4.14](User_Manual.md#414-home-assistant-voice) |
| GPX files (other GPS devices, map programs) | tracks out, routes in | Sim |
| Contact list file | `ratdeckpro/contacts.txt`, one "name TAB address" a line, export and import | Sim |

## Hardware this firmware runs on

| Device | This firmware |
|---|---|
| LilyGO T-Deck Pro (SX1262, 16 MB) | **Yes**: this is the one |
| T-Deck Pro with the 4G modem instead of audio | not tried; the modem is not used |
| T-Deck, T-Deck Plus, T-Pager, Cardputer Adv | No: use [RatSpeak Handheld](https://github.com/ratspeak/ratspeak-handheld) |

| Part | State |
|---|---|
| LoRa 915 MHz | Yes |
| LoRa 868 / 433 MHz | not built or tried |
| microSD, FAT32 | Yes: optional, needed for maps and the Library |
| GPS | Yes |
| E-ink, keyboard, touch, speaker, microphone | Yes |
| Cellular modem | No |

## Keeping this list right

When something is tried with a real device, change its mark here, with the date and what was
used, in the same commit.

| Date | Tried | Result |
|---|---|---|
| 23 Nov 2026 | Marker, T-Deck Pro to T-Deck Pro over LoRa | Yes |
| Nov 2026 | ATAK feed over WiFi, radio to a PC | valid CoT received |
| 1 Dec 2026 | MyFam / YourFam, four simulated radios | Sim |
