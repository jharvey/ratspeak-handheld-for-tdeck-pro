# RatSpeak T-Deck Pro — Guide

**Audience:** operators holding the device, and developers working on the firmware,
the desktop simulator or the hardware bring-up.  
**Input priority:** **keyboard first**; touch is secondary.  
**Radio priority:** **LoRa mesh / LXMF first**. WiFi (station) is optional.  
**Stable hotkeys:** **I**, **C**, **M**, **P** (do not reassign lightly).

Related code: `StandaloneApp.cpp` (the whole app), `hal/Keyboard.cpp`, `power/`
(energy modes, light sleep), `remote/ScreenMirror.*` (USB screen mirror),
`security/SecretVault.*`, `sim/` (desktop simulator), `tools/gpscheck/` (GPS bench check).

**Figures:** `images/screen-*.png`, the RatSpeak UI on the LilyGo T-Deck Pro bezel and
keyboard. Selection = bold outline; MENU underline under **M** only; bottom underlines
under **C / P / I**.

Status words used below: **Works** (in the firmware and checked on hardware),
**Built** (in the firmware, checked in the simulator or partly on hardware),
**Planned** (designed, not written yet).

---

## 1. How to

Plain step-by-step guides with short videos for each: `docs/HowTo.md` (videos in `docs/videos/`).

### 1.1 Send a message

1. Wake if idle → any key.  
2. **I** → Inbox *(skip if already on Inbox or in the right thread)*.  
3. Select the contact by **touch**, **T**/**V** or **SYM** + number, then **Enter**.  
4. Type the message (**Alt** for case). Nav underlines go off while typing.  
5. **Enter** to send.  
6. Optional **^** back to the list.

```text
I  →  select  →  type  →  Enter  →  ^ (optional)
```

### 1.2 Add / name a contact

**Discover first (two radios):** on each device, Home (**M** then **H**) → **N** Announce ID (or Peers → **R**), then open
**Peers** (**P**) and confirm the other appears.

**Which peers are around now:** on Peers, **H** steps the list through radios heard in the
last **10 min**, **1 h**, **24 h**, then all again (the header shows the limit, e.g.
`Peers 3 H=10 min`). Handy with a long list. Not saved: a restart shows all.

1. **C** → Contacts *(or **P** Peers if they are not saved yet)*.
2. Select the device (touch, **T**/**V**, or **SYM** + digit).
3. **Enter** opens the contact page: **1 Message · 2 Rename · 3 Share · 4 Map number**.
4. **2** (Rename), type the name (**Alt** for case), **Enter** to save.

Row **0** is always **this** device (**MyID**). Rename it the same way to set the
local display name. The default is **TDP-** plus the last four hex digits of the MAC
(e.g. `TDP-0A03`), so units on one table can be told apart; console `name <text>` sets it
too (`name` alone restores the default).

### 1.2a Share a contact

1. Open the contact (Contacts or Peers → row → **Enter**), then **3 Share**.
   Row **0 MyID** shares this radio.
2. The Contacts list now reads **Send <name> to:**. Pick who gets it, **Enter** (**^** cancels).
3. It goes as an ordinary LXMF message, readable on any client:

```
Contact card: Mom
39543b0f5fb5a72a2cb23b3014bd650a
```

On a RatSpeak T-Deck Pro the chat shows **[card] Mom** and the compose line offers
**[Enter] save card: Mom**: **Enter** on the empty draft saves it as a contact. Until
that contact announces (or a path is found), messages to it may wait in the queue.

### 1.2a2 Groups (2026-11-22, simulator)

One message to a named set of up to 8 contacts. Steps for users: `docs/HowTo.md`,
"Groups"; design, limits and tests: `docs/groups_report.md`.

| What | How |
|---|---|
| Open | **C** Contacts, then **G**: the Groups list (last row **New group**, also **N**) |
| Group page | **1 Message · 2 Members · 3 Rename · 4 Share · 5 Delete** (5 twice) |
| Members | every saved contact; **Enter** puts it in **[x]** or takes it out; **^** done |
| Group chat | also the first rows of the Inbox ("group"); incoming shows **NAME: text**; own messages show **2/3 delivered**, **1 to send**, **1 failed**; **MIC** = who got the last one |
| On the air | one ordinary LXMF message per member through the outbox (about 3.5 s apart), tagged with LXMF field 0x0B = `"<8 hex group id> <8 hex send number> <group name>"`; other clients show a normal direct message |
| Share | **4**, pick a member: one plain-text message per member, `Group card: <name> #<id> <part>/<parts>`, member name, address. The chat shows **[group] ...**; **Enter** on the empty draft joins (or updates) the group and saves unknown members as contacts |
| A radio without the group | shows the message in the sender's chat as **[GROUP NAME] text** |
| Storage | NVS `rs_groups` (up to 8 groups); outbox group marks in `rs_outbox` blob `g2` |

### 1.2b Long lists: pages and search

Inbox, Contacts and Peers hold up to 48 rows, shown in pages: Contacts 10 rows (digits
**0–9**), Inbox / Peers 9 rows (digits **1–9**). The header shows **p2/3**.

- **N** / **B**: next / previous page. **G** / **V** move across page edges.
- Digits pick a row on the page you are on.
- **F** = find: type part of a name or hash (any case); the list filters as you type.
  **Enter** keeps the filter, **^** clears it (changing list also clears it).

### 1.2c Lock the device with a password

**M → S → 3 → 2** (Idle splash):

- **3 On + password**: with no password yet, it asks for a new password (4–32 chars), then
  the same again; the lock turns on only when both match (no match: it says so and asks
  again; **^** cancels and leaves the lock off). The keyboard types capitals unless
  **Alt** is held.
- **5 Set / Change password**: current password (when one is set), new (4–32 chars),
  repeat. Typed characters show as `*`; **MIC** shows / hides what you typed (also on
  the lock prompt; hidden again after each field).
- **6 Remove password** (asks the current one) · **7 Lock now**.
- **Top side button** (BOOT, GPIO0): a short press locks at once from any screen and shows
  the idle screen in its locked form (the same as Lock now; a voice recording or
  walkie-talkie call is ended first). With no password it just shows the idle screen. The
  **bottom side button** restarts the unit; every start ends on the idle screen, locked if
  a password is set (not on a new unit: the setup wizard shows). Console `btn` presses the
  top button. Holding it during a reset is still the ESP32 USB download mode.

Locked: the idle splash says **LOCKED | press a key**; a key shows the password prompt
(time, unread count only; **^** clears, again goes back to the splash; the prompt falls
back to the splash after 30 s). Messages keep arriving. 3 wrong tries are free, then
30 s, 60 s … up to 16 min between tries (also after a reboot). Touch is off and the USB
console only answers status commands (`pw clk id lock ev rl sdinfo energy`).

The password is the SecretVault password (§12): once set, the device **also locks at
every boot**, and saved WiFi passwords stay sealed until it is typed (WiFi auto-connect
waits). Picking Off / On (no password) keeps that; remove the password to stop it.

### 1.2d Share my status (position and battery)

In a chat, **MIC** opens the share menu (**MIC** or **^** goes back). **B** there changes
what a share carries: position + battery (the default), position only, battery only.

1. **Share …** sends once, as a normal message any LXMF client can read:
   `My location: 29.42412, -98.48611 (+-10 m, 14:32). Battery 84%` or `My battery: 84%
   (14:32)`. Without a fresh fix (GPS resting in Balanced / Saver, or indoors) it sends the
   last fix with its age, `My last location: … (35 min old)`, or the manual location
   (S.2.4), and wakes the GPS for a visit. The message also carries Sideband's telemetry
   field (LXMF field 0x02: time, location, battery), so Sideband puts the unit on its map.
2. **Auto-share …**: Enter steps off → every 5 → 15 → 30 → 60 min → off. Off by default; a
   new one starts with position + battery.
3. **Auto-share for**: 1 h / 4 h / until off (applies to the next and the running share).
4. **Show them on the map** (their last shared position, see §8.1; the row also shows their
   battery %).
5. **Voice message**.

In a group chat **MIC** shows who got the last message; **L** there opens rows 1 to 3 for
the group (each member gets a copy, sent one after the other through the outbox).

Auto updates are short (`Loc: 29.42412, -98.48611 14:32 Bat 84%`, `Bat: 84% 14:32`). One is
due every interval and goes out when the unit moved > 50 m or the battery changed by 5
points or more, else at every second interval. The GPS is woken for a visit when one is due;
with no fix after 3 minutes, or with the GPS off (S.2, standby, a power mode without GPS),
the battery goes alone (position only: nothing is sent). In Check-in mode updates wait for
the window. The chat header shows **[loc+bat 15m]** (or **loc** / **bat**) and the top bar a
small pin while any auto-share is on. Kept per contact or group (NVS rs_ashare, 8 at most).

On a RatSpeak unit a received share shows as **[loc]** / **[bat]**; **Enter** on the empty
draft opens a position on the map. Automatic updates make no alert, fold into the newest
line in a contact's chat and are left out of a group chat; one is marked read at once when
nothing else is unread. The sender's newest position and battery are kept per contact
(NVS rs_cpos): Atlas marker, contact page (row 1 battery and its age, row 4 the position's
age). Not done: reading Sideband's telemetry field on receive (the engine stores only the
audio and group fields); a stored record per update (the store has no single-record delete).

### 1.2e Markers (items of interest, ATAK-style)

A marker is a place with a type (hazard, person, vehicle, camp, water, meet-up, other) and a
note of up to 23 characters. On the Atlas **J** lists them nearest first with distance and
direction (`1 : hazard 640 m NE`, the note, who made it, its age); the last row makes a new
one. **Alt+J** makes one at the map cross. The form: **1** type, **2** where (the map cross
or from my position), **3** distance and **4** direction (N, NE, E ...) from my position,
**5** note, **6** save. One marker: **1** show it on the map (a black triangle; selected:
hollow with a ring and a dashed line from me), **2** send it to a contact or a group
(groups first), **3** twice within 3 s removes it. **J** in the list shows the contacts with
a shared position nearest first; **Enter** shows one on the map.

Sent as text any LXMF client reads: `Marker: hazard at 29.42412, -98.48611 (bridge out)`.
The receiving unit keeps it (from the sender), draws it and shows the chat row
`[marker] hazard 640 m NE of you: bridge out`, measured from its own position; **Enter** on
the empty draft opens the map on it. The same marker again (same maker and type, within
15 m) updates the note instead of adding a copy. Kept in NVS rs_mark, 24 at most: a new one
replaces the oldest received one, or the oldest when all are own. Console: `mark`,
`mark new <type> <lat> <lon> [note]`, `mark rel <type> <metres> <degrees> [note]`,
`mark send <n> <hex32|g<n>>`, `mark del <n|all>`, `mark list`, `mark near`.

**ATAK feed** (S.3 WiFi, last row; off by default): while WiFi is up, every 30 s the unit
sends Cursor-on-Target XML over UDP to ATAK's SA multicast 239.2.3.1:6969: itself
(`a-f-G-U-C`, name, battery), each contact's shared position up to an hour old, and each
marker as a coloured spot (`b-m-p-s-m`). ATAK / WinTAK / iTAK on the same WiFi show them
with no TAK server. Console `cot` (on, off, to <ip> [port], every <s>, now, listen <port>);
code in CotFeed.cpp. It also receives on 6969: ATAK units as squares on the Atlas (`cot atak`),
their markers as markers from ATAK. Not tried with a real ATAK phone yet.

### 1.3 First-boot setup: the setup wizard

A new device (no settings saved and no identity from an earlier boot) opens the **setup
wizard** at its first boot; a unit that was used before never sees it by itself (a wizard
left unfinished comes back at the next boot). **M → S → 6** (Identity) row 6 **Run
setup wizard** runs it again. One screen per step, `Setup 3/10` in the header: **Enter**
keeps what is shown and goes on, **^** goes back a step, a digit picks a row (on a choice
step it also goes on), **0** skips the rest (left as it is).

| Step | What |
|------|------|
| 1 | Welcome (what RatSpeak is, the keys) |
| 2 | Device name (**1** = change; default TDP-xxxx) |
| 3 | Time zone (**1** = next zone); the clock sets itself from GPS or radios heard (by hand: S.2.1) |
| 4 | Clock: **1** 24 h (13:45) / **2** 12 h (1:45 PM): top bar, idle screens, Settings |
| 5 | Energy mode: Full / Balanced (default) / Saver / Check-in (§6) |
| 6 | Idle screen: Splash / Map / Library page / If found (asks for the text, §4.1) |
| 7 | Simple / Advanced (stored; Simple mode itself comes later, today both are the same) |
| 8 | Password lock: none / set one (§1.2c) |
| 9 | Import contacts: **1** listen over the radio (every contact card that arrives is saved; the other radio uses S.7 **Share all contacts**), **2** read `ratdeckpro/contacts.txt` from the SD card |
| 10 | Done: a summary; **Enter** announces this radio and finishes |

Then, if you like: theme (**M → S → 3 → 1**), WiFi (**M → S → 2**), and meet the other
radio (Announce ID on both → **P** → name the contact, §1.2 → test send, §1.1).

A **second LoRa RatSpeak device** in range is needed to check messaging.

### 1.4 Install on a T-Deck Pro

1. Plug in USB. Build env **`tdeck_pro_standalone`** in PlatformIO.  
2. Upload. On these boards the esptool "stub" often fails ("Unable to verify flash
   chip connection"); the ROM loader works and needs **no buttons**:

   ```bash
   ~/.platformio/penv/Scripts/python.exe ~/.platformio/packages/tool-esptoolpy/esptool.py --chip esp32s3 --port COM8 --baud 115200 --before default_reset --after hard_reset --no-stub write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x10000 .pio/build/tdeck_pro_standalone/firmware.bin
   ```

   If a board will not enter the loader by itself: hold the **top** button, press and
   release the **bottom** button, then release the top one.  
3. Serial console: **115200** baud (§11).  
4. Continue with §1.3.

**Bench build without LoRa** (antenna disconnected — never transmit without one):
`RS_NO_RADIO=1` keeps the SX1262 unpowered (`LORA_EN` low), so it can never transmit.

```bash
PLATFORMIO_BUILD_FLAGS="-DRS_NO_RADIO=1" PLATFORMIO_BUILD_DIR=".pio/build_noradio" pio run -e tdeck_pro_standalone
```

### 1.5 See the device's screen on a PC (USB remote)

`sim\run-live.bat COM8` opens the desktop simulator window in **live mode**: it shows
the real device's e-ink contents and sends the PC keyboard / mouse to the device (§10.3).

### 1.6 Make the battery last longer

**M → S → 4** (Power) and pick **Balanced** (a day-to-day choice) or **Saver** (longest
runtime). Keys and incoming messages stay immediate in every mode; see §6 for what
changes. While USB power is plugged in the device runs **Full** anyway (row 5).

---

## 2. Physical controls

| Key | Browse mode | Entry mode |
|-----|-------------|------------|
| **I** | Inbox | types letter |
| **C** | Contacts | types letter |
| **P** | Peers | types letter |
| **A** | Atlas (offline map; on a list row with a position: that contact). Nothing on the Atlas itself | types letter |
| **M** | MENU overlay (**H**ome · **S**ettings · **C**ontacts · **P**eers · **I**nbox · **A**tlas · Lib**r**ary) | does **not** open the menu |
| **T** / **V** | Up / down (no global Home key: **M** then **H**) | — |
| **N** / **B** | Lists: next / previous page. Home: **N** = Announce ID | — |
| **L** | Locate (find): lists (type to filter), Atlas (a place), Library reader (text) | — |
| **K** | Atlas, Library, Rat Trap, Chess: the keys card (also the middle tab, which shows where you are + "K keys"; Contact / Inbox are not highlighted there) | — |
| **1**–**9**, **0** | Lists: select row on the page. Settings: select **and** activate row 1–9, **0** = row 10 | digits (numeric fields) |
| **Enter** | Activate / open | Send / save |
| **Alt** | — | Case shift while typing |
| **SYM** | — | Digits / symbols |
| **Shift** (tap alone) **= ^** | Back | Back / cancel |
| **MIC** | Full e-ink refresh (clears ghosting) | — |

There is **no S hotkey**: Settings is **M → S**. Touch is secondary (MENU tab, bottom
tabs, list rows, settings rows). Idle wake is **key only**.

The keyboard boots in caps lock (letters type upper case; **Alt+letter** flips case).
The TCA8418 holds only 10 events, so keys are also read while the panel is refreshing
and queued (48 events) — nothing typed during a refresh is lost.

---

## 3. Navigation model

**Browse:** hotkeys and underlines active; **T/V** move; digits select (Settings rows
activate).  
**Entry:** a text field or the compose line is focused — **M/C/P/I** do not navigate.  
**MENU overlay:** **M** opens a column under MENU; top bar stays visible.  
**Settings:** sub-pages form a stack; **^** returns to the exact row you came from.
Row text is `n : Kind : Name` with the value underneath. Kinds: **Menu** (opens a page),
**Toggle**, **Pick** (Enter steps to the next value), **Entry** (type a value),
**Action**, **Info**.  
**Scroll:** **v more** / **^ more** appear only when more rows exist.

---

## 4. Screen map & figures

### 4.1 Idle splash
![Idle splash](images/screen-idle.png)

Pick the idle screen in **S.4.2 row 8 "Idle screen"** (Enter steps through them). Every one
has the same top banner (one function, `drawIdleTop`; since 2026-11-22):

| Where | Shows |
|---|---|
| top left | the battery picture of the status bar (bolt = charging, plug = on USB), the battery % (**+** while charging) and under it the time left on battery (**~12h**) or **USB** |
| top right | the time with its zone, the date (MM/DD/YYYY) under it |
| bottom line | the radio's name in bold on the left; new messages on the right (**3 NEW** in bold, else "no new") |

The wake / LOCKED / plug-in line at the bottom is unchanged. The banner is redrawn when the
minute, the battery % or the new-message count changes, as before (no extra panel
refreshes). **Press a key to wake** (touch does not wake). The simulator can start with a
realistic uptime for the Splash: `uptime = 1d2h` in the device's `sim.ini` (the how-to
videos use that).

- **Splash:** logo, plug status, uptime, time zone.
- **Map:** the map around you (GPS fix, else the saved position, else the card's home view,
  zoom 13), contacts' last positions; the bottom line is the GPS status.
- **Library page:** the page last read in the Library (else the first page of the first
  file), with the reader's wrap setting; "No library page" without a card or files.
- **If found:** "IF FOUND, PLEASE RETURN TO:", the owner text (row 9 "If-found text", up to
  120 characters; **;** (SYM J) starts a new line: name, address, phone / email, a reward
  line), then this radio's name and its LXMF address so a finder with RatSpeak can message
  it (row 10 hides the address). E-ink keeps the picture without power, so it stays
  readable when the battery is flat.

With the password lock on, the locked screen is the chosen idle screen too, except that Map
and Library page show the Splash instead (no position or file text while locked); If found
stays, with only what the owner typed and the radio's name / address.

### 4.2 Home
![Home screen](images/screen-home.png)

Status tiles, **Announce ID**, device name. Bottom **Contact | Atlas | Inbox** (Atlas = the offline map, **A**; Peers is **P** or **M → P**). **N** announces (Announce ID).

### 4.3 Home with MENU overlay
![Home with MENU overlay](images/screen-home-menu.png)

### 4.4 Contacts
![Contacts](images/screen-contacts.png)

**0: MyID** = this radio. **Enter** on a row opens the contact page (Message / Rename /
Share, §1.2a). Long lists: pages and **L** find (§1.2b).

### 4.5 Inbox (list)
![Inbox list](images/screen-inbox.png)

Per-row **unrd ##** when unread.

### 4.6 Inbox thread (typing)
![Inbox compose](images/screen-inbox-compose.png)

The typing strip wraps at words and grows from 1 to 3 lines as the message needs (the last
3 lines when it is longer, so the cursor stays in view); the hint line ([Enter] send ...)
stays under it and the messages above keep the rest of the screen. Contact and group chats.
A message holds up to 120 characters.

### 4.7 Settings root
![Settings](images/screen-settings.png)

### 4.8 Settings S.4 Screen & I/O
![Settings S.4](images/screen-settings-s3.png)

### 4.9 Settings S.5 Power, S.5.7 Custom and S.5.8 Check-in sched
![Settings S.5 Power](images/screen-settings-power.png)
![Settings S.5.7 Custom](images/screen-settings-power-custom.png)

Simulator screenshots (`sim/scripts/power.txt`): Saver selected; Custom with CPU set to 240 MHz.

---

## 5. Settings tree (`S.*`)

```
S     Settings                      ← M then S
├── S.1   Mode                      Minimal / Typical / Everything (default; kept over a power
│                                   cycle), Touch screen ON / OFF (keys only; OFF on a new unit),
│                                   S.1.5 Typical features. Minimal: the menu has Settings,
│                                   Contacts, Inbox only; Settings shows S.1 only; P / A do
│                                   nothing; the middle tab is Menu; waking from the idle screen
│                                   (or unlocking) goes to the Inbox. Typical: the features of
│                                   S.1.5; LoRa (S.8), Diagnostics (S.10), TCP hub and Remote
│                                   console only with "Advanced". Row numbers 10+: two digits
│                                   ("1 0"; a lone 1 waits 1.2 s, then opens row 1); 0 = row 10.
├── S.2   Time & Location
│   ├── S.2.1  Set RTC              hour, minute, month, day, year → Apply
│   ├── S.2.2  Time zone            18 zones (EST … UTC+9)
│   ├── S.2.3  Enable GPS           shows heard/in-view satellites, "backup cell low", or "resting"
│   ├── S.2.4  Manual location      latitude / longitude / clear
│   ├── S.2.5  Sync GPS now         needs a fix
│   ├── S.2.6  Auto GPS sync        boot + daily
│   ├── S.2.7  GPS position         lat, lon, satellites; or the last fix and its age
│   ├── S.2.8  Location auto-share  how many contacts; Enter = stop all (set in a chat, §1.2d)
│   ├── S.2.9  Waypoints            list with distance; Enter = show on the map (§8.1)
│   ├── S.2.10 Track                breadcrumb recording on/off
│   ├── S.2.11 Clear track          Enter twice
│   └── S.2.12 Coordinates          Decimal 29.42412,-98.48611 / Deg min sec 29 25'27"N 98 29'10"W /
│                                   MGRS 14R NT 4984 5508 (10 m): map header, GPS lines, lists.
│                                   Messages keep decimal degrees (other clients read them);
│                                   with MGRS a manual share also names the grid square.
├── S.3   WiFi                      status, IP
│   ├── S.3.3  Scan networks        pick → saved: join; new locked: type password
│   │   └── …  Join WiFi            Password · Auto-connect · Join (saves on success)
│   ├── S.3.4  Saved networks       up to 8; passwords sealed (§12)
│   │   └── …  Saved network        Connect now · Auto-connect · Password · Forget
│   ├── S.3.5  Disconnect           radio off, auto-connect paused until a manual join
│   ├── S.3.6  TCP hub              Reticulum TCP client while WiFi is up: on/off, host, port,
│   │                               status, "Use RatSpeak hub" (rns.ratspeak.org:4242); default off
│   └── S.3.12 Remote console       (Advanced) the serial console over WiFi to a relay (tools/netcon):
│                                   on/off, home relay host, port (4404), key, internet relay
│                                   (host[:port], TLS), status, KB sent; default off
├── S.4   Screen & I/O
│   ├── S.4.1  Theme                White paper / Black ink
│   ├── S.4.2  Idle splash          Off / On (no password) / On + password / timeout /
│   │                               set-change password / remove / lock now (§1.2c) /
│   │                               idle screen Splash / Map / Library page / If found (§4.1) /
│   │                               if-found text / if found: my address shown / hidden
│   └── S.4.3  Key backlight        (a power mode may hold it off)
├── S.5   Power                     energy modes (§6)
│   ├── S.5.1  Full power
│   ├── S.5.2  Balanced             (default)
│   ├── S.5.3  Saver
│   ├── S.5.4  Ultra-low            LoRa listening only
│   ├── S.5.5  On demand            LoRa 2 min after a key
│   ├── S.5.6  Check-in             menu: the Check-in page (§6.7): use it, time (07:30), every
│   ├── S.5.7  Custom               → S.5.7.1–9 knobs (§6.2)
│   ├── S.5.8  Check-in sched       the same Check-in page (time · every · next · waiting · clock)
│   ├── S.5.9  Energy monitor       per-part mAh vs gauge, trend graph (§6.5)
│   ├── S.5.10 Full power on USB    ON (default) / OFF
│   ├── S.5.11 Standby when idle    ON / OFF (default): GPS off after the hours below without a key (§6.2a)
│   ├── S.5.12 Standby after        1 / 3 / 6 (default) / 12 / 24 h
│   ├── S.5.13 Now                  CPU MHz and % of time asleep, or "STANDBY for N min"
│   └── S.5.14 Battery draw         mA and estimated time left (gauge)
├── S.6   Battery                   volts, %, current, charger status, capacity
│   ├── S.6.8  Battery log          internal RAM ring / SD CSV, dump to USB
│   └── S.6.10 Reset calibration
├── S.7   Identity                  destination, display name, LXMF address, Announce,
│   │                               Run setup wizard (§1.3), Share all contacts (a card per
│   │                               contact to one radio), Export / Import contacts
│   │                               (<SD>/ratdeckpro/contacts.txt, "name<TAB>32 hex" per line)
│   ├── S.7.10 Phone / PC setup     web page over WiFi / own hotspot: contacts, groups, name, file
│   │                               (remote/WebSetup; encrypted with a code, QR; not in Minimal)
│   └── S.7.5  Identities           slots; New identity (make + switch + restart); per slot:
│                                   Switch (restart) / Erase (key deleted; the active one is
│                                   replaced by a new identity first). Enter twice to confirm.
├── S.8   LoRa                      915 MHz; link preset (Long Fast / Long Slow / Medium / Fast Short)
├── S.9   Alerts                    beep, vibrate, volume 0 (silent) / 20 … 80 (default) / 100 %
│                                   (plays the new level), test
├── S.10  Diagnostics  (keys 1 0, or 0)  paths/links, LXMF queue, peers, protocol, pauses,
│   │                               uptime, stress test, S.10.8 Check this unit (self-test),
│   │                               S.10.9 Ready for a trip?
│   ├── S.10.10 GPS signals         live: a bar per satellite heard (strength 0-50 dB-Hz, number
│   │                               below, by system), fix / no fix and for how long, USB or battery
│   └── S.10.11 Field log           a line a minute to <SD>/ratdeckpro/field.log (§ GPS); not in Minimal
└── S.11  Storage  (keys 1 1)       heap, PSRAM, flash, messages, SD card (+ S.11.5 SD: status,
                                    mount, unmount, log file, archive, USB drive, back up, restore,
                                    update firmware, S.11.5.11 Drive + COM port), secrets key,
                                    S.11.7 Encrypt stored data (security/DataCrypt)
```

---

## 6. Power & energy modes (S.5) — Works (light sleep verified 2026-11-10)

The ESP32-S3 awake is the biggest single load (~50 mA of a ~80–100 mA total); a powered
GPS adds ~20–30 mA, the LoRa receiver ~10 mA, the audio path ~15–20 mA while it runs.
The energy modes trade background responsiveness for runtime. **Keys and incoming LoRa
messages are immediate in every mode**, because they wake the processor directly.

### 6.1 The modes

| | **Full power** | **Balanced** (default) | **Saver** | **Ultra-low** | **On demand** | **Check-in** |
|---|---|---|---|---|---|---|
| CPU clock (awake) | 240 MHz | 240 MHz | 240 MHz | 240 MHz | 240 MHz | 240 MHz |
| Light sleep, wake every | never | **1 s** | **60 s** (on the minute) | **5 min** | **5 min** | **5 min** |
| Stay awake after a key | — | 15 s | 5 s | 5 s | 10 s | 10 s |
| LoRa receiver | on | on | on | on | **2 min after a key** | **in the windows** (§6.7) |
| GPS | always on | every 15 min | every hour | off | one fix on a key (≤ every 15 min) | same |
| WiFi / key backlight | allowed | allowed | off | off | off | off |
| Touch | on | on | 1 min after a key | 1 min after a key | 1 min after a key | 1 min after a key |
| Map wakes GPS (§8.1) | yes | yes | no | no | no | no |
| Battery draw | ~48 mA, ~67 with GPS | ~9–10 mA | ~7 mA | ~7 mA (est.) | ~6 mA (est.) | ~6 mA (est.) |
| Runtime (~1450 mAh) | ~21–30 h | ~5–6 days | ~6–8 days | ~8 days | ~10 days | ~10 days |
| Messages in | immediate | immediate | immediate | immediate | only while LoRa is on | only in a window |

Plus **Custom** (your own knobs, §6.2). Runtimes on S.5 come from these bench numbers.
Ultra-low, On demand and Check-in all sit on the **~4 mA board floor** (§6.6): parts
that stay powered whatever the ESP32 does. A month (~2 mA) needs that floor lowered first.

**Full power on USB** (S.5.10, default ON): whenever USB power is present the device
runs **Full**, whatever mode is chosen, and goes back to the chosen mode when unplugged.
The Power row on the Settings root then reads e.g. `Saver (USB: Full)`.

Modes are stored in NVS namespace `rs_power` and survive reboots.

#### 6.2a Standby when idle (S.5.11, S.5.12)

For a radio that mostly sits on a shelf and is picked up now and then. With the option ON,
the unit runs in the chosen mode while someone uses it. After **Standby after** hours
(1 / 3 / 6 / 12 / 24, default 6) without a key or touch it goes into **standby**: GPS off,
WiFi off, key light off, touch off, the CPU asleep between 5 minute wake-ups, and the idle
screen up with `STANDBY | press a KEY` on its bottom line. LoRa keeps listening (duty-cycled
receive, as in Ultra-low), so messages still arrive and are notified as usual. From Full,
Balanced or Saver the standby profile equals Ultra-low (~7 mA estimated, against ~67 mA for
Balanced with the GPS always on); On demand and Check-in keep their own LoRa schedule.

Standby ends only with a real key (or a touch): the chosen mode is back at once, the GPS
starts a fix, WiFi rejoins, and the idle timer starts again. A message arriving, console
commands, console keys (`k`) and the soak test do **not** end it and do not reset the timer.
Standby also applies on USB power (it overrides *Full power on USB*). The last GPS fix stays
on the map and in Time & Location with its age. The option is OFF by default; it is saved
in NVS `rs_power` (`sby`, `sbyH`).

Console: `standby` (state), `standby on|off`, `standby after <1|3|6|12|24>`, `standby now`,
`standby wake`, `standby test <seconds>` (bench: a timeout in seconds, not saved). `pw`
prints the state too. Simulator: `sim/scripts/standby.txt`, `standby_after.txt`,
`standby_pair.py` (a message arriving in standby).

### 6.2 Custom knobs (S.5.7)

Choosing **Custom** the first time copies the mode you were in, then each row changes
one knob (Enter steps to the next value):

| Row | Knob | Values |
|---|---|---|
| 1 | CPU speed | 240 · 160 · 80 MHz |
| 2 | Sleep, wake every | never · 1 s · 5 s · 10 s · 30 s · 1 min · 5 min |
| 3 | Awake after key | 3 · 5 · 10 · 15 · 30 · 60 s |
| 4 | LoRa radio | ON (messages) · 2 min after a key · OFF (no messages in or out — the radio chip sleeps) |
| 5 | GPS | Always on · Every 15 min · Every hour · Off · When used |
| 6 | WiFi | allowed / OFF |
| 7 | Key backlight | allowed / OFF |
| 8 | Touch | always on / 1 min after a key |
| 9 | Map wakes GPS | ON = opening the map starts a GPS visit (§8.1) / OFF = the map shows the last fix (default) |
| 10 | Reset to Balanced | |

Example: GPS off but snappy UI → Custom, CPU 240, sleep "never", GPS Off.

### 6.3 How it works underneath

- **CPU clock:** `setCpuFrequencyMhz()`. 80 MHz is the lowest clock that keeps the PLL,
  USB console and peripherals running normally.
- **Light sleep** (`power/LightSleep.cpp`): the CPU clocks stop but RAM, PSRAM and every
  pin level are kept, so the e-ink image stays, the LoRa radio keeps listening and
  nothing re-initialises. Wake-up takes about a millisecond. Wake sources:
  - **timer** — the mode's wake interval (Saver lands on the minute so the clock stays right);
  - **key** — TCA8418 INT (GPIO 15, low); the chip's interrupt is acknowledged before each sleep;
  - **touch** — CST328 INT (GPIO 12, low), not while the idle splash shows;
  - **LoRa packet** — SX1262 DIO1 (GPIO 5, high = RX done); the radio's edge interrupt is
    re-armed after the wake and the packet is read at once.
- **Why light sleep needed a build change:** the vendored ESP-IDF *deep*-sleep backports
  (`vendor/esp_idf_compat/rtc_sleep.c`, `rtc_init.c`, pulled in by `core/compat/`)
  replace the SDK's own functions and break *light* sleep on IDF 4.4.7: every
  `esp_light_sleep_start()` ended in a watchdog reset (reason 7) within a second, which
  made Balanced/Saver boot-loop on battery. Found by bisection (a bare sketch sleeps on
  the same boards; with RatSpeak's sources it resets; without those two files it works).
  The `tdeck_pro_standalone` env leaves them out; the T-Deck Pro uses no deep sleep.
- **When the CPU stays awake anyway** (the "blocker", console `pw`): within the stay-awake
  time after a key; the first 15 s after boot; a redraw or queued key pending (not while
  the idle splash shows — the splash is redrawn when a key wakes it); a LoRa packet being
  read or sent; **frames queued in the LoRa interface** and **3 s after any LoRa wake**
  (so delivery proofs and path responses go out before sleeping again); LXMF messages
  waiting to be sent; **WiFi on**; **GPS powered** (its serial data would be lost);
  screen mirror active; **a USB host attached** (unless `usbsleep` — the USB console
  disconnects while asleep and reconnects on wake).
- **Messages while asleep:** a LoRa packet wakes the CPU at once; it then stays awake while
  the LoRa interface has frames queued, for 3 s after the wake, while **received messages
  are still being written to flash** (the delivery proof is sent only after the write, and
  the write-queue task is frozen in light sleep), and it wakes for the protocol's next
  scheduled reply (path response). With these, a sleeping receiver delivered 14/14
  messages at 1.3 sender frames per message, as well as an always-awake one.
- **GPS rail off → UART TX held low:** with the GPS unpowered, an idle-high UART TX line
  back-powered the receiver through its RX pin (+18 mA, the old "27 mA floor"). The UART
  is released and TX driven low whenever the GPS rail is off.
- **LoRa receive duty cycle** (2026-11-11, every mode except Full): the SX1262 listens
  in short windows and warm-sleeps in between (`SetRxDutyCycle`). At SF11 / 250 kHz a
  symbol is 8.2 ms and the RNode-style preamble 18 symbols (147 ms), so a 45 ms window
  (incl. 5 ms TCXO start-up) every 126 ms always overlaps ≥ 4 preamble symbols; on a
  preamble the chip stays in RX for the whole frame. **Senders need no change**; the
  receiver listens ~36 % of the time. Driver details (`core/radio/SX1262.cpp`): windows
  sized from SF/BW/preamble (RadioLib's formula); TCXO delay cut from 640 ms to the
  shortest of 5/10/20/40 ms that passes a cold-start check (5 ms on every unit so far),
  restored when continuous; re-armed after every frame; any SPI access that wakes the
  sleeping chip is noticed (BUSY high > 3 ms) and the cycle resumed (`rxHeal`, before each
  CPU sleep); header errors also raise DIO1 so a broken frame re-arms at once.
  Setting: console `rxdc 0` (continuous) / `rxdc 2..8` (preamble symbols per window,
  default 4), NVS `rs_power/rxdc`.
  Measured 2026-11-11, COM9 in Balanced on battery (`bench`), COM5 sending at −9 dBm:

  | COM9 | Gauge, quiet, CPU asleep | 14 messages | Sender frames / message |
  |---|---|---|---|
  | continuous RX (`rxdc 0`) | 13–14 mA | 14/14 | 1.00 |
  | duty cycle (`rxdc 4`), CPU asleep | **8 mA** | 14/14 (one by LXMF retry) | 1.36 |
  | duty cycle, CPU awake | — | 14/14 | 1.00 |

  The receiver decoded every frame sent (19/19, no CRC errors). The extra frames were a test
  artifact: a reply (proof) is sent only after the message is saved, which took 15–20 s on
  that unit's large store, so with a message every 20 s late replies collided with the
  sender's next transmission. Timed one message at a time (`ev` trace), the duty cycle and
  continuous receive give the same delay (save 14.2 vs 15.5 s), and replies arrive only
  ~350–400 Hz off frequency, so the 5 ms TCXO start is fine. After the message-store fixes
  (§14) the save takes ~1.3 s and send → proof ~7 s. `rxdc 0` restores continuous
  receive.
- **Touch** is held in reset while the idle splash shows (every mode: key-only wake, no
  accidental touches) and, with "Touch: 1 min after a key" (Saver), except for 60 s after
  the last key or touch. Saves ~2 mA.
- **Before each sleep** the e-ink power stage is switched off (GxEPD2 leaves it on after a
  refresh; the next refresh powers it again, ~50 ms).
- **Audio is power-gated in every mode:** the DAC/amplifier rail (GPIO 41) and the I2S
  clocks + DMA (which run continuously even when silent) are on only while a sound plays
  and switch off after 3 s of silence. Switching on costs ~20 ms before a beep.
- **LoRa off:** the interface stops (queued frames are dropped) and the SX1262 goes to
  warm sleep (~1 µA). Its power rail (GPIO 46) stays on: cutting it while the ESP32
  drives the SPI lines back-powers the chip and *raises* the draw (measured +20 mA).
- **GPS schedule:** a "visit" powers the receiver (GPS_EN, GPIO 39) until a fix has held
  for 20 s (which also syncs the clock if Auto GPS sync is on) or 3 minutes pass, then
  powers it off until the next interval. The backup cell keeps satellite data, so later
  visits are usually hot starts. S.2.3 shows `resting (Every hour)` between visits.
- **WiFi off:** the radio is turned off and scans / auto-connect are refused with a toast.
- **Key backlight:** lit only if S.4.3 is ON **and** the mode allows it.
- **Battery estimate:** S.5.7 shows the gauge's average current and its TimeToEmpty.

### 6.4 Measuring

- Console `pw`: mode, knobs, % asleep, wake counts by cause, the current blocker, battery,
  unread messages and LXMF queue.
- Console `bench <s>` (max 4 h): turns the charger's input off (BQ25896 EN_HIZ) and its
  I²C watchdog off (otherwise the charger re-enables its input after 40 s, e.g. while the
  CPU sleeps), so the board runs from its battery with USB still connected. Ends by time,
  below 3.55 V, or `bench 0`; every boot switches the charger input and watchdog back on.
  Refused below 3.70 V or with no battery.
- Console `usbsleep <s>`: allow light sleep with a USB host attached (the console drops
  during each sleep). `rl` dumps the RTC power log, which survives resets and records
  voltage, current, uptime and sleep counts every wake, plus a BOOT line per reset.
- `pset <knob> <value>` sets one Custom knob; `epdoff 0|1`, `audio 0|1`, `gpio <pin> <0|1>`
  and `txp <dBm>` are bench switches.

Measured 2026-11-10 (gauge average current, battery 4.1–4.2 V, USB attached with the
charger input off — identical to an unplugged run on COM9):

| Configuration | Asleep | Battery draw |
|---|---|---|
| 240 MHz, never sleeps, LoRa on, GPS off (Full) | 0% | ~48 mA |
| same with GPS on | 0% | ~67 mA |
| 240 MHz awake, before the audio / front-light / GPS fixes (COM8, 11-09) | 0% | ~99 mA |
| 80 MHz, never sleeps, LoRa off | 0% | ~79 mA |
| Saver preset, between GPS visits | 98% | **~7 mA** |
| wake every 1 s, LoRa listening (Balanced-like) | 87% | ~9 mA |
| wake every 60 s, LoRa off, touch on | 98% | ~8 mA |
| before the GPS UART fix, same config | 98% | ~26 mA |
| board alone, ESP32 in deep sleep, every rail off (tools/sleepcheck floor) | — | ~5 mA |
| board alone, ESP32 in light sleep | — | ~7 mA |

So asleep: ~5 mA is board hardware the firmware does not switch (sensor hub, keyboard and
e-ink controllers, mic, SD card, regulators), ~1.5–2 mA the ESP32 + PSRAM in light sleep,
~2 mA the touch controller unless gated, ~1–2 mA the LoRa receiver. A GPS visit costs
~68 mA while it lasts (ends after a 20 s fix, after 3 min, or after 60 s with no satellite
heard).

Mistakes this measuring caught: cutting the LoRa rail with SPI lines driven back-powers the
SX1262 (+20 mA); an idle-high GPS UART line back-powers the GPS (+18 mA); GPIO 45 (front
light on v1.1) was driven high as "touch reset" (+2 mA).

**LoRa stress tests** (receiver in a sleeping mode on battery, senders at −9 dBm on one table):

| Receiver firmware / setup | Messages | Delivered | Sender frames / message |
|---|---|---|---|
| sleeping, before the reply fixes (2 h, 2 senders) | 161 | 45% | ~9.3 |
| never sleeping, 240 MHz (control) | 42 | 100% | ~1.1 |
| sleeping, all fixes, fresh store (1 sender, 20 min) | 14 | **100%** | **~1.3** |

A message store bloated by thousands of test messages slows every write (and boot, to ~2
minutes); that also delays proofs. Separate storage issue, tracked in Future_steps.txt.

### 6.5 Energy monitor (S.5.9)

**Settings → Power → Energy monitor** shows where the battery charge goes. The board has one
current sensor (the gauge, total only), so the split is an **estimate**: the time each part
spends in each state × its bench-measured current (CPU awake by clock or asleep, LoRa
listening, LoRa transmit airtime × PA current at the set power, GPS powered, WiFi on, key
light, touch scanning, audio path, e-ink refresh time, SD mounted, board base). The gauge's
average current over the same time is the **measured** total; *Other* = measured − estimated
shows how good the estimate is. On USB power there is no battery measurement.

- Rows: trend graph · view (last closed period / this period so far) · measured · estimated
  total · each part largest first (mAh and %) · Other · % awake and battery %.
- **Trend graph:** average current per period, newest right (filled bar = measured,
  outlined = estimate only), the period in progress at the right edge, and the largest
  consumers over the shown periods.
- Periods are 1 hour; records go into a 48-entry ring in RTC memory (kept through resets,
  lost on a power loss). Console: `energy` (dump), `energy period <s>` (e.g. 300 for
  testing), `energy clear`.

**E-ink refreshes:** a partial (non-blinking) refresh takes ~0.7–0.8 s and a full (blinking)
one ~1.1–1.8 s at a few mA — with the clock updating once a minute that is well under
0.1 mA on average. The panel datasheet (GDEQ031T10) recommends a full refresh after about 5
partial ones to stop afterimages building up; partial refreshes do not wear the panel.
RatSpeak does a full refresh whenever the idle splash appears and on wake, and MIC forces
one at any time.

### 6.6 Board floor (2026-11-10)

`tools/sleepcheck` (`floor d 14`: ESP32 in deep sleep, all switchable rails and pins low,
charger input off) measures **~4 mA** (gauge 3–5 mA; its average filter lags for minutes).
That is what is left with the ESP32 effectively off: the always-on 3.3 V buck and 1.8 V
LDO, gauge, charger, keyboard controller, SD card, e-ink controller, sensor hub.

Four units, `floor d 8 300` (8 × 5 min deep sleep), 2026-11-10:

| Unit | SD card | BHI260 boot status | Gauge avg current | Battery voltage over 35 min |
|---|---|---|---|---|
| COM6 | no | 0x18 (idle, no firmware) | 3–4 mA | −2 mV |
| COM3 | no | 0x38 (firmware loaded) | 3–4 mA | −3 mV |
| COM5 | no | 0x38 (firmware loaded) | 4–6 mA | −4 mV |
| COM9 | yes | 0x18 | **0 mA** | −4 mV |

- **The gauge cannot resolve this.** COM9 reads 0 mA while its voltage falls like the
  others: below a few mA the BQ27220 reading is dominated by its deadband and per-unit
  offset. The real floor is somewhere around 1–5 mA; only a meter in series with the
  battery will say.
- Neither a loaded BHI260 (COM3/COM5) nor the SD card (COM9) stands out.
- With 30 s cycles (a full reboot each) the reading also showed a burst every ~7.5 min
  (7–8 mA, −13 mV dip, slow decay); with 5 min cycles it mostly disappears.
- **Next: measure it properly.** Planned rig (~$15): an INA226 current-sensor board
  (0.1 Ω shunt, ~25 µA steps) in the battery's + lead via a cut JST-PH 2.0 mm extension
  (IN+ battery side, IN− board side), read over I2C by a small ESP32 that logs to the PC
  over USB; continuous logging shows wake bursts and the true average. A USB inline
  tester does not work for this (it measures the charger input). Then the e-ink
  controller's deep-sleep command and the keyboard controller.
- **Rig software (2026-11-11):** `tools/inalogger` has the logger firmware (ESP32-C3
  SuperMini, SDA 8 / SCL 9, INA226 auto-detected at 0x40–0x4F, ~1.2 ms conversions) and
  `log.py` (CSV, window/overall average, charge, wake bursts, battery-life estimate,
  `--zero` offset, `--summary` of a saved CSV). Wiring and use: `tools/inalogger/README.md`.
  Built and self-tested; not yet run on hardware.

### 6.7 Check-in mode (S.5.6, S.5.8)

All devices set to the same schedule (e.g. every hour at :30) keep LoRa **off** except
in a short window around each check-in:

```
 :29:00  LoRa on (1 min early: clocks may differ)
 :30:05  announce (peers learn the path; a GPS-synchronized clock gives its time)
 :30:20  send the messages written since the last window (one every ~3.5 s)
 :31:30  announce again (reaches a peer whose clock is up to ~1.5 min late)
 :33:00  LoRa off until :29 next hour
```

- **Writing a message outside a window** queues it ("Queued for 14:30 check-in", up to 8,
  kept in NVS so a reset or battery swap keeps them); the thread shows each one under the
  history as "queued HH:MM". The console `msg` command queues the same way. Switching to
  another mode sends anything still queued at once.
- **Clock sync, no protocol change.** Reticulum announces carry the sender's time (the
  low 5 bytes of the announce `random_hash`) when its clock is GPS/NTP synchronized, and
  LXMF messages carry their creation time. A device whose own clock is not synchronized
  this boot adopts an announce time outright, and moves forward to a message time (never
  backward, at most 15 min, so a late retry can't pull it back): unsynced devices
  converge on the fastest clock, synchronized ones give true time. A GPS fix now also
  marks the clock synchronized for the protocol (it did not before), so announces carry
  real time.
- **S.5.6 Check-in** and **S.5.8 Check-in sched** open the Check-in page: **Use Check-in
  mode** (on; off goes back to Balanced), **Check-in time** (type hhmm, default **07:30**; with
  the 12 h clock 1-12 plus the **am / pm** row), **Every** (15 min … 24 h), then the next
  check-in, messages waiting, and where the clock came from. Hourly at 07:30 = :30 every hour;
  daily = 07:30 only. (Before 2026-11-13 only the minute was stored: an old minute m is kept
  as 7:m.)
- Clocks must start within ~1 minute (set the clock, or one GPS fix); each window then
  resyncs them. A clock far off (an hour) misses the windows entirely.
- Console: `checkin` (status), `checkin <hh:mm | minute> [every-min]` (bench: any period ≥ 5 min),
  `epoch [secs]` (show / set the clock).

### 6.8 Next

- **Board floor** (§6.6): INA226 logger in series with the battery (the gauge cannot
  resolve it), then e-ink controller and keyboard.
- **Check-in:** done: the outbox is kept in NVS (survives a reset), queued messages show in
  the thread as "queued HH:MM", and leaving Check-in mode sends them at once. RTC drift
  measured over 3 h against the PC clock: +33 ppm asleep on battery, +28 ppm awake
  (about 2.9 s a day), so the 1 min lead covers about 20 days without a clock sync.
- **Repeater / propagation-node sync** for Check-in and On demand.
- **Message store performance:** every LittleFS lookup walks the whole peer directory.
  Done: scans read names only; a record open is one `fopen` (Arduino's open was three
  walks) and `exists()` one `stat`; the duplicate check on an incoming save uses an
  in-RAM message-ID index (seeded at boot, confirmed by loading the one matching record);
  outgoing recovery reads pending keys collected at boot. COM5 boot 281 → 98 s, outgoing
  recovery done 0.5 s after the store scan (sends were rejected "8" for 3+ min before);
  incoming save + proof on COM9 23 → 1.3 s, send → proof 28 → 7 s. Then the peer folders
  were split into subfolders of 64 records (`/messages/<peer>/<counter/64>/`; the old flat
  layout is moved at boot, older firmware can no longer read it): a record `fopen` went
  from ~209 ms to 36 ms, COM5 boot 98 → 29.8 s, send → proof 4–5 s.
- **LoRa receive duty cycle:** done (§6.3), ~13 → 8 mA asleep on the gauge; reply delay is
  the message store, not the radio. Next: the INA226 rig for exact numbers.
- **Deep sleep "storage" mode:** would need the deep-sleep backports, which break light
  sleep — only one of the two can be linked as things stand.
- **GPS power-save mode** on the u-blox M10 (cyclic tracking) instead of full off/on.

---

## 7. Idle & notifications

| Topic | Behaviour |
|-------|-----------|
| Timeout | **S.4.2** (10–99999 s, default 30 s); never while a draft is unsent (with a password lock it locks anyway; the draft is kept) |
| Password lock | **S.4.2** mode 3, see §1.2c |
| Wake | Any **key** |
| Unread on splash | Updates on receive without leaving idle |
| Beep / vibe | **S.9** when enabled |
| With energy modes | The splash and light sleep are independent; in Balanced/Saver the device usually sleeps behind the splash |

---

## 8. GPS — Works (receiver-dependent)

The T-Deck Pro has a u-blox **MIA-M10Q** (UART1, 38400 baud, RX 44 / TX 43, power
GPS_EN 39) with a ceramic patch antenna, and a small rechargeable **MS621FE** backup cell
(J6, charged from 3.3 V through D8 + R15) on its V_BCKP pin.

- The firmware listens to NMEA (GGA, RMC, GSV), counts satellites heard per
  constellation, and logs the receiver's `$GxTXT` notices.
- **Link recovery:** if no valid sentence arrives for 3 s it cycles baud rates and sends
  u-blox "clear saved config + load defaults" (like LilyGo's `GPS_Recovery()`), then
  re-enables NMEA in RAM.
- **Backup-supply fault:** a receiver that reports `CANNOT USE BBR -> NO GNSS OPERATION`
  refuses to navigate. The firmware shows "backup cell low" and power-cycles the
  receiver every minute (every 5 min after 10 tries). On the unit at COM8 this fault is
  permanent under RatSpeak, LilyGo's own test and factory firmware; the unit at COM9
  navigates normally, as do three more units checked on 2026-11-09 (MACs …0E:34,
  …14:48, …17:CC). Suspected cause: the J6 cell or its D8 / R15 charge path on COM8.
- **Bench check of any unit:** `tools/gpscheck/check.sh COMx` flashes a tiny check app
  (LoRa kept off), listens 70 s and prints `VERDICT: GPS OK / GPS FAULT / NO DATA`.
- Console: `g` (status dump), `gp` (power-cycle the receiver), `gr` (hardware reset),
  `gpssky` (every satellite: system, number, strength, elevation), `gpslive <s>` (one line a
  second for s seconds: fix, satellites used, each heard satellite and its strength),
  `gpsraw <n>` (the next n NMEA sentences as received).
- **Fix levels:** the receiver's error estimate (NMEA GST, switched on at power-on; HDOP x 5 m without
  it) gives good (<= 30 m), fair (<= 300 m) or rough. The receiver's report limit
  (CFG-NAVSPG-OUTFIL_PACC) is raised from 100 m to 1600 m, so rough positions are reported too;
  they are shown and shared with their error but kept out of the track (> 100 m).
- **Last position kept:** the last fix survives restarts (RTC memory) and power-off (NVS `gpslast`,
  at most every 10 min); it is restored at boot with its age. Console `gpslast clear` forgets it.
- **Warm start:** at each receiver power-on without an immediate fix the firmware sends the time
  (UBX-MGA-INI-TIME_UTC, error 10 s + 1 % of the time since the last GPS clock set), the last
  position (UBX-MGA-INI-POS_LLH, 5 km / 100 km / 300 km by age) and the receiver's own navigation
  database (UBX-MGA-DBD), which is read out after a fix has held 15 s (then every 30 min) into
  `/gpsdb.bin` in flash. Console: `g` shows what was sent and accepted, `gpsdb dump`,
  `gpsdb restore`, `gpscfg` (reads the settings back), `gpsinject <sentence>` (a test sentence;
  the receiver's own are skipped for 20 s).
- **Receiver RF health** (console `gpsrf`, also `rf=[...]` on each field-log line and in `g`): UBX-MON-RF polled once a minute: antenna state (OK / SHORT / OPEN) and power, noise per ms, AGC (%), jamming indicator. Measured 28 Nov 2026 on TDP-0A04 indoors: antenna OK, noise ~70, AGC 6 %, jamming 7/255, the same with WiFi on or off; satellites at 8-25 dB-Hz with no fix. A weak antenna (owner's conclusion), not a firmware fault: no receiver restarts overnight on battery.
- **Field log** (S.10 row 11, console `fieldlog 0|1`, `fieldlog dump [KB]`, `fieldlog now`): a line a
  minute, and one when the fix comes or goes or USB power changes, in `<SD>/ratdeckpro/field.log`
  (no card: `/field.log` in flash, 300 KB): fix level and error, satellites heard and the eight
  strongest, position, USB, battery, power mode, receiver resets, warm-start result. On except
  in Minimal mode.
- **Remote console over WiFi** (S.3.12, console `netcon`, `netcon on|off`, `netcon host <ip> [port]`,
  `netcon key <key>`; remote/NetConsole.h): while on and WiFi is up, the unit dials out to the
  relay (tools/netcon/relay.py, a service on the build VM, port 4404) and carries the console both
  ways: everything printed is copied there (64 KB ring in PSRAM; while connected a writer waits up to
  300 ms for room, so a dump goes out at network speed; a new connection starts with
  the latest lines), and lines from the relay run like typed ones (lock rules apply; no `sdput`).
  Both ends prove the shared key (HMAC-SHA256 over two nonces). Two relay addresses: the home
  one (plain TCP, tried first, 3 s timeout) and the internet one (`netcon pub <host[:port]>`,
  TLS checked against the Let's Encrypt roots ISRG X1/X2): Tailscale Funnel on the build VM,
  `relay.example.ts.net:8443` (TLS-terminated TCP to port 4404), so a radio on a phone
  hotspot reaches the same relay. TLS buffers come from PSRAM (mbedTLS allocator switched on
  first use); the console task has a 12 KB stack (internal RAM: this framework refuses PSRAM
  task stacks). Status shows "connected (home)" or "connected (internet)". Relay side: `rscon.py list | run <unit> <s> <cmd> | send | follow |
  recent`, logs in `~/rscon/logs/<name>.log`; from the PC `tools/netcon/shot.py <unit> out.png`
  takes a screenshot through the mirror. Off by default; not in Minimal (no WiFi page there).
  WiFi on costs battery: no battery tests with it on.
- **S.10.10 GPS signals** shows the same on the screen, redrawn every 2 s; while it is open the
  unit does not sleep or go to the idle screen (for 30 min after the last key).
- The position (GGA / RMC with a fix) is kept for the map (§8.1).

### 8.1 Offline map — Works (simulator; COM9 with test tiles on its card, 2026-11-11)

The **Atlas** tab in the bottom bar, **A** on any screen, or **M → Atlas** (MENU row 6, hotkey **A**). The map is centred
on the newest position: a fresh GPS fix, else the last fix (however old), else the saved
position (S.3), and follows the own position until you pan (a fix that arrives while the
map is open moves it there). With none of these, it opens on the card's start view `maps/home.txt` (`lat lon zoom`, written by
the tile tool). If the card has no tile under the centre at that zoom, it zooms out to
the deepest level that has one (a card often holds a wide area coarse and a small one
in detail).

**GPS while the map is open:** in Full and Balanced (and Custom with "Map wakes GPS" on),
without a fresh fix, opening the map starts a GPS visit at once (Balanced otherwise powers the
receiver only every 15 min), and asks again each minute while the map stays open and in use.
Saver, Ultra-low, On demand and Check-in keep their own GPS schedule: the map shows the last
fix (or the saved position) and its age. A visit indoors ends after
60 s with no satellite heard. The footer line says what the receiver is doing:
`17T PJ 3037 3462 7sat` (fresh fix) · `fix 28m old, GPS on 45s 3/9 sats` (last fix's age;
searching, 45 s into the visit, 3 satellites heard of 9 in view) · `fix 28m old, GPS next
12m` (receiver off until the next visit) · `saved pos, ...` / `no fix, ...` (no fix since
boot) · `GPS off` (S.3) · `GPS off (power)` (power mode without GPS) · `GPS backup fault`.

Ready-made set (2026-11-12): USGS National Map topo (public domain, credit U.S.
Geological Survey) as 1-bit tiles at `--threshold 150`: the lower 48 states at zoom
3–8 and one state at zoom 9–12, about 6,200 tiles / 50 MB; start view that state at zoom 6.
**Contacts on the map:** every location a contact shares (manual or auto, §1.2d) is kept
as that contact's last position (16 contacts, NVS rs_cpos; older chats add theirs when
opened). Each shows as a tag: its **map number** on a white centre, a black ring, a white
halo outside. **Thick ring** = position less than an hour old, **thin ring** = older (check
the age); **selected** = a second black ring around it. Contacts at the same spot: only the **lowest number** is shown, with a small boxed
**+** at its top right (more here); when T selects one of the others, that tag shows
selected and the bottom line names who it is.
**Map numbers:** set on the contact page (Contacts / Peers → row → **Enter** → **4 Map
number**, type 1–99, Enter) - e.g. your partner = 1, so they win at a shared spot; whoever
had that number takes the old one. Unset: the lowest free number when their first
position arrives. On the map:

- **N** steps through them, newest first, centring each; the bottom line reads
  `#1 Mom 12.4km NE 8m ago` (distance / direction from you, age of the position).
  **N** after the last one, **D** or **Enter**: back to your own position.
- On screen: for 6 s after the map opens the bottom line shows
  `K = nav keys  N 3 contacts`; while a contact is selected the top line reads
  `N next  #+Enter chat  D me`.
- **Type the number, Enter** (e.g. `2` Enter): opens that contact's chat.

From a list (Inbox / Contacts / Peers) **A** on a row shows that contact on the map; in
a chat, **MIC → 5 Show them on the map**, or **Enter** on the empty draft under a received
location. Markers also show on the map idle screen. Console `cpos` (`cpos clear`).

**Waypoints:** on the map **Alt+P** marks one at the map centre: type a name (the default
`WP3` goes on the first key; Enter alone keeps it), Enter. **P** steps through them: the map
centres on it, the diamond is selected, a dashed line runs from your position to it and the
bottom line reads `W2 BALLFIELD 2.1km SW`. **Alt+SYM** twice (within 3 s) removes the selected one. Up to 32
(NVS rs_wpt); **S.2.9 Waypoints** lists them with distance (Enter = show on the map).

**Find a place:** on the map **L** (locate), type the start of a name (add a state to narrow it:
`knoxville tn`), Enter: the 6 nearest matches with kind and distance (`2 Knoxville, PA /
town 246km SE`); a digit jumps there; **Alt+P** right after saves it as a waypoint with that
name; **^** closes the list. Index on the card: `<SD>/ratdeckpro/places/<letter>.txt`
from USGS GNIS (public domain): every US town plus summits, lakes, islands, bays, falls,
gaps, capes and beaches for the route states (252k places, 9.2 MB):

```
python tools/places/make_places.py --gnis DomesticNames_National_Text.zip --out sdcard
python tools/sdcard/push_files.py --port COM5 --dest /places sdcard/ratdeckpro/places/*.txt
```

**Track (breadcrumbs):** **S.2.10** on/off. A point is added when the GPS fix has moved more
than 25 m; in Balanced / Saver the GPS is woken about every 2 minutes for it (sparser
points, small battery cost). The last 1000 points are drawn as a dotted line; all of them
are appended to `<SD>/ratdeckpro/tracks/track.bin`. **S.2.11** clears it (Enter twice).
Console `wpt` (`wpt clear`), `track` (`track add <lat> <lon>`, `track clear`).

The map's bottom line shows the GPS position (`29.42412,-98.48611 8sat`, or `old … 12m`
for the last fix and its age). World overview zoom 0–7 (country, state / province borders
and names, big cities) is drawn from Natural Earth (public domain) by
`tools/maptiles/render_world.py`; USGS topo takes over from zoom 8.
Cards are best formatted with 8 KB clusters (console `sdformat 8192 ERASE-ALL`, erases
the card): a header-less 8 KB tile then takes exactly 8 KB instead of 32 KB.
Tiles can go onto the card over USB with the card left in the unit:
`tools/maptiles/push_tiles.py` (console `sdput`, about 7 tiles/s; `sdls` lists a folder). Atlas keys (2026-11-13):
**T F V H** move up / left / down / right half a screen (a diamond around G), **D** or
**Enter** back to your position (following again), **Z** zoom in, **W** zoom out (wider),
**N** next contact, **P** next waypoint, **Alt+P** add a waypoint, **Alt+SYM** (twice) delete
the selected waypoint, **J** the marker list, **Alt+J** a new marker at the map cross (§1.2e), **O** the map layers (names, contours, woods, marsh marks, hill shading, other, radio coverage; saved in NVS rs_map; default base map only, 2026-11-28; names drawn last in a 2 px white halo, woods hatched every 16 px), **L** locate a place, **G** arrow + distance (§8.1b), **B** track back,
a number + **Enter** opens that contact's chat,
**M** the MENU, **Shift (^)** closes. **C I H** leave the map for Contacts / Inbox / Home;
Peers is **M → P** from the Atlas (P is next waypoint there). **A** does nothing on the Atlas
(next to S: a slip while panning is harmless). **K** (or the middle bottom tab, which reads "Nav / keys" on the Atlas) shows a card
with these keys under the map; the map stays usable above it; K, the tab or ^ hide it. The
hint when the map opens says "K = nav keys". Bottom bar elsewhere: Contact | Atlas | Inbox
with maps on the card, Contact | Peers | Inbox without. The header shows
zoom, centre and the scale-bar length; `*` means the view is not following you. Missing
tiles show a dotted grid and "no tiles".

Tiles are 256×256 Web-Mercator tiles, converted on a PC to a 1-bit format
(`.rmt`, 8 KB each) by `tools/maptiles/make_tiles.py` (from an MBTiles export or a tile
server whose terms allow offline use; `--test` makes labelled grid tiles) and copied to
`<SD>/ratdeckpro/maps/<z>/<x>/<y>.rmt`, or (preferred) compressed into pack files
`<SD>/ratdeckpro/maps/packs/<z>/<bx>_<by>.rmp` (64×64 tiles each, `tools/maptiles/make_packs.py`):
a context-model coder made for 1-bit maps, ~6.5× smaller than raw for USGS topo (half of
deflate; deflate packs, inflated by the ESP32-S3's ROM, are also read). A tile missing from
the packs is read loose. See `tools/maptiles/README.md`. 160 decoded tiles stay in PSRAM
(~1.3 MB), so panning back
and zooming out again need no card read; the SD card is mounted on the first map visit. On COM9: 4 tiles load and the
frame builds in 156 ms; the e-ink full refresh is 1.1 s. Console: `map`,
`map <lat> <lon> [zoom]`, `map close`; bench `maptest <lat> <lon>` writes 18 grid test
tiles (z14–15) to the card (2.1 s).

### 8.1b Track, navigation, arrival alerts, range test, battery (2026-11-13, simulator)

**Track (S.2 row 10, Track page):** Record on/off (a point every 20 m moved, or every 10 min
standing; dotted line on the Atlas; all points in `<SD>/ratdeckpro/tracks/track.bin`), **Track
back** (also **B** on the Atlas: from the nearest track point a line to the earlier points,
one after the other, moving on within 25 m; a beep at the start), **Export as GPX**
(`tracks/track-YYYYMMDD-HHMM.gpx`), Clear (Enter twice). The track logs when the GPS is on
anyway; only Custom with **Track wakes GPS** (S.5.7) asks it for a visit every ~2 min.
**Units** (S.2 row 11): m / km or ft / mi.

**Bearing + distance (G on the Atlas):** for the selected contact (N), waypoint (P) or the
track-back point: a big arrow in a ring, the distance in large digits, the compass direction
and the age of a contact's fix. There is no compass: while moving (GPS speed > 1 knot) the
arrow is relative to the course over ground ("ahead" = up), standing it is north-up. G, Enter
or ^ goes back to the map.

**Arrival alerts (S.9 Alerts row 5):** "tell me when <contact> is within <100 m - 5 km> of
<me | a waypoint>", once or every time (again after they were 25 % further away). Checked when
their shared position arrives: a beep, a vibration and a 15 s message. Up to 8 (NVS rs_geof).

**Range test (S.8 LoRa row 6):** pick the other radio (it does the same); every 15 s (1-4 on
the screen: 10 / 15 / 30 / 60 s) a ping, answered by a pong with the RSSI / SNR heard there.
The screen shows pings, replies, lost %, the last signal both ways, their pings heard and
your position; ^ stops, M leaves it running. Both log to
`<SD>/ratdeckpro/rangetest/rt-<date>-<time>.csv` (time, event, seq, peer, rssi, snr,
peer_rssi, peer_snr, lat, lon, fix). Raw LoRa frames (not Reticulum): nothing reaches the
inbox. On a PC: `python tools/rangetest/rangetest_map.py rt-....csv` writes a KML (Google
Earth, points coloured by RSSI, lost pings red) and an SVG plot. Needs the LoRa receiver on
(not On demand / Check-in outside their windows).

**Battery time left (S.6 row 11, idle strip `~34h`):** the gauge's remaining mAh over the drain
the energy monitor measured on battery (up to the last 13 h); "not enough data yet" before
30 min on battery. **Low-battery notice (S.6 row 12):** off by default; at 5 / 10 / 15 / 20 %
one chosen contact gets "Battery dying (9%). Last position lat, lon (n min old)", once per
discharge (again after charging); queued in check-in mode.

### 8.1a Library (reference texts)

**M → Library** (hotkey **R**): the text files in `<SD>/ratdeckpro/library/` (frequency card,
GhostNet / JS8Call notes, NOAA weather radio list ...), sorted by name. A digit or **Enter**
opens one: pages, header `p3 12% name` (`p3 12% >24 name` when panned); **N** / **V** /
**Space** next page, **B** / **G** previous, **E** / **X** half a page (6 lines) up / down,
**W** wrap on / off, **L** find (any case; jumps to the next match after this page), **^**
back to the list, again to close. Wrap is on for text and off for `.csv`: with wrap off each
file line stays whole on one screen line (the first 255 characters), cut at the screen edge;
**S** / **F** pan left / right half a screen and **D** goes back to the left edge. **K**, or
the middle bottom tab ("Nav / keys"), shows a card with these keys (also in the file list). Plain text only (.txt / .md / .csv); a PDF needs a text
version first. Copy files over USB without removing the card:

```
python tools/sdcard/push_files.py --port COM5 M:
atspeak-inforequencies_quick_reference.txt
```

(8 KB pieces through `sdput <len> <crc> <path> <offset>`; any size.)

**Map files over USB, fast: `sdtar`** (2026-12-05). The map picker (`docs/maps/picker.html`,
"Send over the USB cable") and `tools/maptiles/push_tar.py --port COM9 <file.tar>` stream whole
map .tar files; the radio unpacks them onto the card. `sdtar [skip]` answers `[SDTAR] ready 16384 2`;
then frames `<u32 length><u32 crc32><data>` (up to 16 KB, up to 2 unanswered), each answered
`[SDTAR] got <n>` as soon as it is in the radio's memory; a length-0 frame ends it
(`[SDTAR] done <files> <skipped> <bytes>` once everything is on the card).
Speed on 0A03 (2026-12-05): **~410 KB/s** onto the card, against 75 KB/s with `sdput`. How:
- a task on core 0 reads the USB Serial/JTAG FIFO itself (64 bytes at a time) into a 512 KB PSRAM
  ring while the loop on core 1 writes the card. HWCDC's own receive path (arduino-esp32 2.0.x)
  passes every byte through a queue inside the interrupt and tops out near 230 KB/s; it also has no
  flow control (bytes are dropped once its 17 KB queue is full). Reading the FIFO directly, the USB
  hardware itself holds the PC back (NAK), so nothing is lost. The task exists only during a transfer
  (its stack is internal RAM) and gives the HWCDC interrupt back at the end;
- each file stays open from first to last byte (sdput opened, appended and closed per 16 KB);
- whole .tar files: one command for the hundreds of packs in one;
- during a transfer the loop does its normal round only every 250 ms (WiFi, mesh and relay stay up),
  draws nothing and does not sleep; the screen shows "Receiving maps" when a send starts, and a
  banner along the bottom ("USB: receiving maps 9.1 GB 410 KB/s", the whole send) is stamped into
  every frame (like the build line), so it also shows over the idle screen; only its rows are
  refreshed, every 30 s. It goes a minute after the last .tar (2026-12-06).
- a card write error (errno 5 seen once in hours) closes and reopens the file (`r+`), seeks back to
  the last confirmed byte and writes the piece again, up to 3 times; `sdtar fail=N` fakes it for tests.
HWCDC can also leave a short answer in its TX ring (the IN_EMPTY interrupt cleared while the FIFO was
not writable): the reader calls `Serial.flush()` for 300 ms after each `got`.
Card writes hold the shared SPI lock. Any error ends it (`[SDTAR] err <why>`; the half file is
removed; what is still on the way is thrown away until the line is quiet for 0.5 s); `skip` keeps
files already there with the right size. Only members under `ratdeckpro/` with plain names
(letters, digits, `. _ - /`), no `..`; USB console only (not over the WiFi relay).
Tests: `tools/maptiles/sdtar_fuzz.py` (simulator), `tools/maptiles/sdtar_stress.py` (a real unit).

### 8.2 SD card

The card shares the SPI bus with the e-ink panel and the radio; all three take the shared
SPI lock (the e-ink driver since 2026-11-11), so the storage worker can use the card while
the screen refreshes. S.11 → SD card: status, mount, eject, battery log file, and
**Message archive** (off by default): with it on and a card present at boot, every new
message is also written to `/ratdeckpro/messages/` on the card (a backup copy; flash keeps
everything as before). On COM9 a save with the archive takes 0.2–0.45 s and boot is
unchanged (~15 s). The old mount at 20 MHz failed on COM9's 32 GB card; SDStore mounts
at 4 MHz, then 16 MHz. Console `sdinfo`, `sdarc 0|1` (applies at the next boot).

### 8.3 Full flash — Works in the simulator

Messages live in LittleFS (about 8 MB on the 16 MB layout; a message takes one 4 KB block,
so roughly 1,500 messages fit beside the other files). When a new message is saved and the
flash is **85 %** used, the oldest messages are removed (oldest first, across all
conversations) until it is **80 %** used. The newest 10 messages of every conversation, and
outgoing messages still queued or sending, are never removed for space; with the SD archive
on, a flash copy is only removed when the card holds it. The first removal shows "Oldest
msgs auto-removed". If nothing can be removed and the flash reaches **92 %**, new messages
are refused ("Storage full: msgs refused", repeated every 10 min); the last 8 % stays free
for identity, ratchet, contact and announce files. An incoming message that is refused is
not lost: its delivery proof is only sent after a save, so the sender keeps retrying.

Usage is read after about 1 % of the flash could have been written (about every 10 messages
on the device). Simulator (`--flashkb 2048`, 4 conversations): 1,500 messages saved, the
oldest 1,142 removed in 40 passes of ~0.2 s, no failed writes. Before this change a full
flash failed every later write (messages, announce order, ratchets) without a word.
Console `flash` (use and removal stats); bench `msgfill <count> [conversations] [bytes]`.
Outgoing messages are only removed once delivered or failed (a "sent" one may still be
retried). The new-message beep follows saved incoming messages, not the unread count, so it
still sounds when a save also removed old unread messages. Stress tests: `Stress_test_plan.md`,
`tools/stress/pingpong.py` (two devices, numbered messages, `hb` heartbeat, `msgstat`).

### 8.4 Boot with many messages: record index — Works in the simulator

Boot used to open every saved message to count unread ones, find unsent ones and seed the
duplicate check. On the unit each open costs ~36 ms, so 376 messages took ~16 s of a 29.8 s
boot, and a store near the 85 % mark (~1,400 messages) would have taken over a minute.

Now the firmware keeps a **record index** in RAM: for every message on flash its number,
direction, status, read flag, revision and the start of its message ID (24 bytes each, ~34 KB
for 1,400). Every save, status change, read mark, removal and conversation delete updates it.
After **30 s without a change** it is written to `/msgindex.bin` (one file, checksummed). The
file is deleted before the first change after it was written, so after a power cut there is
either a current index or none.

At boot the message folders are listed once (names only, no file opened). When the listing
matches the saved index (same messages in every conversation), boot uses the index and opens
one message per conversation (for the preview line). Otherwise (no file, a power cut during a
change, older firmware wrote messages in between) boot reads every message as before and
builds the index from that, so the next boot is fast again. Opening a thread, the inbox list,
"mark read" and the duplicate check also use the index instead of reading messages.

Simulator, 1,400 messages: 1,400 opens -> 8, message start 1.5 s -> 0.2 s. The index is off
while the SD archive is on (flash then only holds a cache of the card). Console `msgidx`
(status) and `msgidx check` (compare with every message on flash; stress tests).

---

## 9. Hardware notes (T-DeckPro V1.1, 25-09-15)

| Function | Part | Pins / bus |
|---|---|---|
| MCU | ESP32-S3, 16 MB flash, 8 MB QSPI PSRAM | USB-Serial-JTAG console |
| Display | 3.1" e-ink GDEQ031T10, 240 × 320 | SPI CS 34, DC 35, BUSY 37, RST 16 |
| Keyboard | TCA8418, 4 × 10 matrix | I²C 0x34, INT 15, backlight 42 |
| Touch | CST328 | I²C 0x1A, INT 12, RST 45 |
| LoRa | SX1262, TCXO, DIO2 RF switch | SPI CS 3, IRQ 5, RST 4, BUSY 6, enable 46 |
| GPS | MIA-M10Q | UART 44/43, enable 39 |
| Gauge / charger | BQ27220 / BQ25896 | I²C 0x55 / 0x6B |
| Haptics | DRV2605 | I²C 0x5A |
| Audio | I²S amp | BCK 7, DOUT 8, WS 9 |
| SD card | | SPI CS 48 |

**Back-power rule (measured, do not regress).** A signal line held high into a chip whose
rail is off powers that chip through its I/O protection diodes:

| Line | Chip | Extra sleeping draw | Fix in firmware |
|---|---|---|---|
| GPS UART TX (GPIO 43), idle-high | MIA-M10Q, GPS_EN (39) low | **+18 mA** (floor 26 → 8 mA once fixed) | UART ended, TX driven low, RX input whenever the GPS rail is off |
| LoRa SPI lines driven | SX1262, enable (46) low | **+20 mA** | LoRa "off" = radio sleep; the rail is never cut with SPI driven |

Any new rail switching must park every line into that chip low (or high-Z) first.
The same note sits next to the GPS pins in `config/BoardConfig.h`.

The battery gauge often stops at ~85% when full (the charger terminates before the
gauge sees the taper), so each device learns its own full point at a charge-done and
scales by it. S.6.9 "Calibrated" (console `batcal`, `batcal reset`) says yes once the
radio has seen one real full charge (NVS rs_bat key fullSoc present) and one run to the
empty switch-off after it (useMah; also from console `bench empty` on USB). Until the
first full charge it charges to Full whatever the limit is. `factory keepwifi` keeps the
learned values (and /intmap); the charge settings in rs_bat go back to the defaults.

---

## 10. Desktop simulator (`sim/`) — Works

A Qt app that runs **the real firmware** (`StandaloneApp.cpp`, keyboard driver, LVGL,
storage, the Rust protocol) on simulated hardware, in a window drawn like the device:
light frosted case, black keys with their symbol legends, the e-ink screen.
Full instructions: `sim/README.md`.

### 10.1 What it is for

- Try firmware changes without flashing.
- Run several simulated devices that talk to each other over a simulated LoRa "air"
  (UDP multicast — also across PCs on the same LAN).
- Scripted checks (exit code 0 = PASS) and screenshots for guides like this one.

### 10.2 Running

```bat
sim\build-sim.bat
sim\run-sim.bat alice
sim\run-script.bat sim\scripts\smoke.txt
```

Each name keeps its own identity, settings, messages and SD card under
`sim\build\simdata\<name>\`. The side panel sets battery %, USB / charge-done, GPS fix,
real e-ink timing, WiFi access points, and has a USB serial console box.

In the simulator the energy modes run their full logic (profiles, GPS schedule, sleep
decisions, statistics); "light sleep" is a 20 ms pause, since there is no hardware to
power down.

### 10.3 Live-device mode

```bat
sim\run-live.bat COM8
```

No firmware runs on the PC: the window shows the **real device's screen** over USB
(like VNC) and sends keys, clicks and console lines to it. The device mirrors only while
the PC's 2 s heartbeat arrives and stops 6 s after the last one. Scripts work here too,
so tutorials can be driven on real hardware. Protocol (`remote/ScreenMirror.h`): `@M`,
`@K`, `@T` in; `@HELLO`, `@FB <y> <rows> <crc16> <base64>`, `@ST` out. While mirroring
the device does not light-sleep.

---

## 11. USB serial console (115200 baud)

| Command | Does |
|---|---|
| `t:<text>` | send `<text>` in the open thread |
| `a` | announce |
| `h` `i` `c` `p` `s` | go to Home / Inbox / Contacts / Peers / Settings |
| `d` | dump the battery log |
| `g` / `gp` / `gr` | GPS status / power-cycle / hardware reset |
| `pw` | power status: mode, knobs, % asleep, wakes, blocker, battery |
| `pm0` … `pm3` | set mode: Full, Balanced, Saver, Custom |
| `bench <s>` | run from battery with USB attached (charger input + its watchdog off) for up to 4 h; `bench 0` stops |
| `usbsleep <s>` | allow light sleep with a USB host for `<s>` s (the console drops while asleep); `usbsleep 0` blocks it |
| `pset <knob> <v>` | set a Custom knob and switch to Custom: `cpu 80\|160\|240`, `wake <s>`, `awake <s>`, `lora 0\|1`, `gps 0-4`, `wifi 0\|1`, `kbl 0\|1`, `touch 0\|1`, `mapgps 0\|1` |
| `blog 0\|1` | internal battery log off / on (RAM ring, 120 samples) |
| `rl` / `rl 0` | dump / clear the RTC power log (survives resets: time, uptime, mV, mA, USB, sleeps; a BOOT line with the reset reason at every boot) |
| `sleeptest <ms> [guard] [stop]` | diagnostic: one timer-only light sleep; stop bits 1 audio, 2 GPS, 4 LoRa |
| `msg <32 hex> <text>` / `id` | send a message to a destination hash / print this device's destination |
| `standby` / `standby on\|off` / `standby after <h>` / `standby now\|wake` / `standby test <s>` | Standby when idle (§6.2a): state / the option / hours 1, 3, 6, 12, 24 (saved) / enter or leave now / bench timeout in seconds (not saved) |
| `rxdc 0\|2..8` / `tcxo` | LoRa receive duty cycle off / preamble symbols per window (default 4, saved); bench: TCXO cold-start check at 5–640 ms |
| `txp <dBm>` | LoRa transmit power, −9…22, saved (bench builds with `RS_BENCH_TX_DBM` default to it) |
| `epdoff 0\|1` / `audio 0\|1` / `gpio <pin> <0\|1>` | bench switches: e-ink off before sleep, audio path, raw output pin |
| `energy` / `energy period <s>` / `energy clear` | energy monitor: per-period measured and estimated mAh by part (§6.5) |
| `checkin [min [every]]` / `epoch [secs]` | check-in schedule and status; show / set the clock (§6.7) |
| `pm0`…`pm6` | Full, Balanced, Saver, Ultra-low, On demand, Check-in, Custom |
| `L` | toggle key backlight |
| `map` / `map <lat> <lon> [zoom]` / `map close` | offline map: open (GPS / saved position) or at a place, status (§8.1) |
| `sdinfo` / `sdarc 0\|1` | SD card status / message archive setting (next boot, §8.2) |
| `maptest <lat> <lon>` | bench: write 18 grid test tiles around a point to the card |
| `rmconv [<peer>\|all]` | bench: list conversations / delete one / delete all |
| `flash` / `msgfill <n> [conv] [bytes]` | flash use + old-message removal stats / bench: store n fake messages (§8.3) |
| `flashcap <n>` / `flashcap 0` | stress test: old-message removal starts after ~n more messages (RAM only, §8.3) |
| `hb` / `hb <s>` / `hb 0` | stress-test heartbeat line (memory, outbox, unread, saved incoming, flash) once / every s seconds / off |
| `msgstat <peer>` | stress test: a conversation's records by direction and status, numbered test messages (count, duplicates, gaps) |
| `msgidx` / `msgidx check` | record index status (§8.4) / compare it with every message on flash |
| `btn` | press the top side button: lock and show the idle screen (no password: just the idle screen); allowed while locked |
| `lock` / `lock now` | password lock status (locked, password set, idle mode, wrong tries, wait) / lock now |
| `ids` | identity slots (active marked) and TCP hub status |
| `netcon` | remote console over WiFi: status and last error; `netcon on` / `off`, `netcon host <ip> [port]`, `netcon key <key>` (8-47 chars, same as the relay's), `netcon pub <host[:port]>` (internet relay, TLS; `-` = none) |
| `contact <32 hex> <name>` | bench: save a contact (list tests) |
| `grp` | groups (§1.2a2): list; `grp new <name>`, `grp add <n> <32 hex>`, `grp rm <n> <32 hex>`, `grp del <n>`, `grp send <n> <text>`, `grp share <n> <32 hex>`, `grp open <n>` (the group chat), `grp who` (who got the last message), `grp hist` (rows of the open chat) |
| `FORMAT` | erase and format the data partition |
| `@…` | screen-mirror protocol (§10.3) |

Log prefixes: `[BOOT] [CFG] [POWER] [BENCH] [GPS] [LORA] [WIFI] [EINK] [BAT] [UI] [PROTO] [MSG] [RTCLOG]`.

---

## 12. Secrets at rest (SecretVault)

Saved secrets (today: WiFi passwords) are never written to flash as plaintext.
`security/SecretVault` derives a key with PBKDF2-HMAC-SHA256 (10 000 rounds) from
**password + chip MAC + a random per-device salt** (NVS `rs_vault`), then seals each
secret with AES-256-GCM (random nonce, SSID as associated data).

- **Default:** a built-in password, applied automatically at boot. It keeps
  WiFi passwords out of plain sight only: a dump taken from the radio comes with everything
  needed to open them. Messages, contacts and the identity are not encrypted in the flash.
- **Your password (S.4.2, §1.2c):** the lock password is the vault password. At boot the
  vault stays locked until it is typed, so WiFi auto-connect waits; changing or removing
  it re-seals the saved WiFi passwords with the new key.
- **Strongest option (not enabled):** ESP32-S3 flash + NVS encryption. Burns eFuses and
  can't be undone, so it is a deliberate per-device decision.

---

### Round 2 (1 Dec 2026)

- **One record for the password** (`SecretVault` `Rec`): salt, verifier, rounds (40 000 for an own
  password), state and sealed data key, with a counter and checksum, in NVS and in the last 4 KB
  of the core dump partition. The newer good one wins.
- **Encrypted storage** (`DataCrypt`, S.11.7, opt-in): LittleFS under AES-256-XTS (128-byte units,
  linker `--wrap` of `esp_partition_read` / `write`), private NVS values under AES-256-GCM
  (`--wrap` of `nvs_*`, list in `SealedNs.h`). Random 64-byte key, sealed with the password.
  `cryptGate()` asks for it before storage and radio start. In-place conversion in 32 KB pieces,
  each first copied to the end of the spare app slot: a cut-off run carries on.
- **SD backup** (`BackupCrypt`): one ChaCha20-Poly1305 file, key PBKDF2 of its own password,
  checked to the end before a restore wipes anything.
- **Signed firmware** (`FwKey.h`, `SysImage`, `tools/sign_fw.py`): ECDSA P-256 and a security level.
- **Remote console** (`NetConsole`, RSCON2): authenticated key check, then ChaCha20-Poly1305
  records both ways; `tools/test/relay_link_test.py`.
- **Message space:** strangers' messages are removed first (`MessageTransactions::setKnownPeers`).

## 13. Stable hotkey policy & implementer checklist

**I / C / M / P** must stay. Settings is reached via **M → S** only. **Alt** = case in
entry mode.

1. Browse vs entry gates **I/C/M/P**.  
2. Underlines only when the action works.  
3. Settings rows are built by one function per page; count, numbering, digit jumps and
   touch hits all come from it.  
4. Input handlers request a redraw; only `loop()` renders.  
5. Idle: key wake only.  
6. Announce never implies private-key export.  
7. Hardware changes for power go through `powerApply()` only.

---

## 14. Roadmap (near term)

| Item | Status |
|---|---|
| Energy modes Full / Balanced (default) / Saver / Ultra-low / On demand / Check-in / Custom (§6.1) | Works |
| Light sleep | Works: deep-sleep backports excluded from the T-Deck Pro build (§6.3) |
| Sleeping draw 27 → ~7 mA (GPS UART back-power fix, touch gating) | Done |
| LoRa delivery to a sleeping receiver | Done: 14/14 at 1.3 frames/message |
| Energy monitor: per-part estimate vs gauge, hourly trend graph (§6.5) | Works |
| Check-in mode: scheduled LoRa windows, outbox, peer clock sync (§6.7) | Works on 2 units; outbox in NVS, queued messages in the thread; RTC drift ~2.9 s/day |
| Board floor ~1–5 mA with the ESP32 off (§6.6) | Gauge cannot resolve it; INA226 logger software ready (`tools/inalogger`), needs the parts wired; then e-ink controller / keyboard sleep |
| GPS check of all five units (`tools/gpscheck`): only COM8 has the backup fault; COM3, COM5, COM6, COM9 OK | Done — report to LilyGo next |
| Message store performance (slow writes and boot with many messages) | Done: COM5 boot 281 → 29.8 s (sharded folders), incoming save 23 → 1.3 s, send → proof 28 → 4–5 s |
| Offline map from SD tiles (§8.1) | Works: simulator and COM9 (test tiles); PC tile tool done; real map tiles need an MBTiles export or an allowed tile server |
| SD card: shared-bus locking, message archive (§8.2) | Works on COM9 (32 GB card); archive off by default; flash trim still not wired |
| Full flash: oldest messages removed from 85 %, refused at 92 % (§8.3) | Works in the simulator; time the usage check (LittleFS walk) on a unit |
| Fast boot with many messages: saved record index (§8.4) | Works in the simulator; measure boot on a unit with ~1,000 messages |
| Idle password lock = vault password, boot lock, lockout (§1.2c) | Works (simulator; COM5 smoke test) |
| Share a contact as an LXMF message, save on receipt (§1.2a) | Works in the simulator (two devices) |
| Lists: 48 rows, pages, find (§1.2b) | Works (simulator) |
| TCP hub client (S.3.6), identity slots (S.7.5) | Identities work in the simulator; TCP is device-only (sim: settings only), not yet tried against a hub |
| LoRa RX duty cycle in sleeping modes (§6.3) | Works: 14/14, ~13 → 8 mA asleep (gauge); reply latency same as continuous (the ~1 in 3 retries were a test artifact) |
| Deep-sleep storage mode, GPS power-save | Planned |
| Repeater / propagation-node sync for Check-in and On demand | Planned |
| Simulator: show power state / sleep % in the side panel | Done: Power box "Now" line (mode, asleep %, sleeps, MHz, LoRa); `winshot` captures it |

---

## 15. Document history

| Ver | Notes |
|-----|--------|
| 0.1 | Initial draft: how-to, device figures, settings tree, LoRa-first bring-up |
| 0.2 | Energy modes (S.4 Power), renumbered settings (Battery S.5 … Storage S.10, key 0), GPS diagnosis, hardware table, simulator + live mode, console reference, roadmap |
| 0.3 | Light sleep fixed (deep-sleep backports excluded), sleep blockers for LoRa replies and the idle splash, audio gating, e-ink power-off, sleeping-current and LoRa stress measurements, bench console commands |
| 0.4 | Mode ladder (Ultra-low, On demand, Check-in; Balanced default), energy monitor, Check-in mode and peer clock sync, board floor on four units, roadmap refresh |
| 0.5 | LoRa receive duty cycle (§6.3, ~13 → 8 mA asleep), back-power rule table (§9), INA226 logger rig software (§6.6) |
| 0.6 | Duty-cycle reply "misses" explained (store save delay, test timing); message store scans by name (boot 281 → 129 s) |
| 0.7 | Message store: one-walk record open, duplicate-ID index, pending-outgoing cache (boot 98 s, save 1.3 s, proof 7 s); peer-ratchet save no longer reports a busy store as a flash failure; Check-in outbox in NVS, queued messages in the thread |
| 0.8 | Message folders split into 64-record subfolders, moved at boot (COM5 boot 98 → 29.8 s, proof 4–5 s); RTC drift measured (~2.9 s/day); `rmconv` bench command |
| 0.9 | Offline map (§8.1) with the PC tile tool; SD card on the shared SPI lock, optional message archive (§8.2); GPS position parsed |
| 0.10 | Full flash handled (§8.3): oldest-first removal, refusal with a reserve, notices; simulator flash size limit (`--flashkb`) |
| 0.11 | Thread status labels fixed (sent / delivered were swapped, failed showed "s5"); new-message beep no longer missed when old messages are removed; stress tools (`hb`, `msgstat`, `flashcap`, `tools/stress/pingpong.py`) |
| 0.12 | Sending no longer freezes the screen when the radio is busy (was up to 16-24 s): busy or within 3 s of the last send, the message goes to the outbox ("Queued: radio busy") and is sent in the background, in order |
| 0.13 | Boot no longer opens every saved message: a record index (saved after 30 s without a change, checked against the file names at boot) replaces the scan (§8.4); opening threads and mark-read use it too |
| 0.14 | Password lock (§1.2c), contact sharing (§1.2a), list pages + find (§1.2b), TCP hub (S.3.6), identity slots (S.7.5) |
| 0.15 | Boot: the outgoing-recovery wait stops when recovery is done (was a fixed 3 s); boot phase times on the console (`[BOOT] <ms> <phase>`). Outbox saved without padding (NVS key `q2`, ~6x less NVS wear when messages queue) |
| 0.16 | Standby when idle (S.5.11 / S.5.12, §6.2a): after 1-24 h (default 6) without a key the GPS, WiFi and key light go off and the CPU sleeps, LoRa still listening; a key brings the chosen mode back. Off by default; console `standby` |
| 0.17 | Top side button (BOOT, GPIO0) = lock: a short press locks and shows the idle screen from any screen (no password: the idle screen); it also wakes the CPU from light sleep. Every start ends on the idle screen (locked with a password) instead of Home / Inbox. Console `btn` |
