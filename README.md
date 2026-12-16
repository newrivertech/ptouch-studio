<div align="center">

<img src="data/icons/128/io.github.tombueng.PtouchStudio.png" width="96" alt="">

# P-touch Studio

**Labels for Brother P-touch tape cassettes — on Linux, over Bluetooth, without the vendor software.**

[![CI](https://github.com/tombueng/ptouch-studio/actions/workflows/ci.yml/badge.svg)](https://github.com/tombueng/ptouch-studio/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

</div>

<img src="data/screenshots/main.png" alt="P-touch Studio" width="900">

Brother ships no Linux application, and the tools that do exist treat the printer
as a destination only: they have no idea which tape is loaded. P-touch Studio asks
the device directly — before every print.

## What it does

- **Detects the tape instead of guessing.** The inserted cassette is read over
  Bluetooth, in the background and once more right before printing. If the layout
  does not match the loaded tape, you hear about it before material is spent.
- **A preview that tells the truth.** The print head cannot reach the edges of the
  tape — on 12 mm tape only 9.9 mm are printable. The preview shows that strip, and
  preview and print go through the same renderer.
- **Automatic font size** that really fills the printable height, measured from the
  glyphs rather than from the font metrics.
- Any installed font, alignment, fixed or growing length, margins, line spacing,
  frame, mirroring for transparent tape, copies.
- **Pictures, QR codes and barcodes** beside the text, on either side and scaled
  to the printable height. Barcodes are sized by module width rather than by the
  space available — a bar squeezed below a quarter millimeter is unreadable, and
  the application says so before the tape is spent.
- **Batch printing** from a list: one label per line, `|` splits lines within a
  label. Combined with a single cut at the end this is the cheap way to label a
  whole shelf.
- **Templates** for recurring labels — everything except the text is kept.
- **Symbols and emoji**, inserted from a palette. Outline symbols (★ ⚠ ✓ → Ω €)
  print as crisp vectors; pictographs such as 🔧 📦 come from a color bitmap font
  that no PDF can embed, so those labels are rendered as a grayscale image instead
  — which is exactly what the preview then shows.
- **Guided setup**: find the device, pair it, create the Bluetooth port and the
  print queue — from inside the application.
- **Command line** for batches and scripts.
- **Localised** interface: English, German, French, Spanish, Italian, Dutch and
  Polish, chosen automatically from the system language.

## Installation

### Debian, Ubuntu, Linux Mint

```bash
sudo apt install ./ptouch-studio_0.3.0_amd64.deb
```

### Fedora, openSUSE

```bash
sudo dnf install ./ptouch-studio-0.3.0-1.x86_64.rpm
```

### Arch Linux

```bash
cd packaging/arch && makepkg -si
```

The CUPS driver `printer-driver-ptouch` lives in the AUR, so build with an AUR
helper (`paru -S ptouch-studio`, `yay -S ptouch-studio`) or install that package
first — plain `makepkg` does not resolve AUR dependencies and fails with
`target not found: printer-driver-ptouch`. `/usr/bin/rfcomm`, which binds the
Bluetooth port, is in `bluez-deprecated-tools` (official `extra` repo) and is
pulled in automatically.

### Everything else (AppImage)

```bash
chmod +x P-touch_Studio-x86_64.AppImage
./P-touch_Studio-x86_64.AppImage
```

The AppImage carries the application. The CUPS backend has to live in the system,
because CUPS starts it as a process of its own:

```bash
sudo install -m 700 ptouch-cups-backend-x86_64 /usr/lib/cups/backend/rfcomm
```

Prebuilt packages are on the [releases page](https://github.com/tombueng/ptouch-studio/releases).

A Flatpak manifest lives in `packaging/flatpak/`, but note what a sandbox cannot
do: it has no `lp`, no `bluetoothctl` and no way to install a CUPS backend, so it
covers designing and exporting labels only. Printing wants one of the packages
above. See [docs/publishing.md](docs/publishing.md).

### Building from source

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```

Needs Qt 6.2 or newer, a C++20 compiler and CMake ≥ 3.21. `libqrencode` is
optional — without it everything works except QR codes. At runtime it wants
`bluez`, `cups` and the P-touch CUPS driver from
[philpem/printer-driver-ptouch](https://github.com/philpem/printer-driver-ptouch),
packaged as `printer-driver-ptouch` on Debian and Ubuntu and in the Arch AUR. On
Arch, binding the RFCOMM port additionally needs `bluez-deprecated-tools`.

## Setup

The wizard opens by itself on first start. It finds the printer, pairs it and
creates the Bluetooth port and the print queue; the system part asks for the
administrator password once.

The same from a terminal:

```bash
ptouch-studio setup      # find, pair and configure
ptouch-studio check      # show what is still missing
```

Over Bluetooth the setup asks the printer which RFCOMM channel its serial port
uses — it is not the same on every machine. Should that ever pick the wrong one,
`ptouch-studio channels` lists what the printer offers and
`ptouch-studio setup --channel N` (or the channel box in the wizard) sets it by
hand.

The printer may stay connected to your phone throughout — that does not interfere
with pairing.

## Usage

```bash
ptouch-studio                              # graphical interface

ptouch-studio print "Workshop"             # tape width comes from the printer
ptouch-studio print "Line 1" "Line 2"      # several lines
ptouch-studio print -w 24 -a left "Shelf A"
ptouch-studio print -n 3 "Three times"
ptouch-studio print --pdf sample.pdf "Test"   # check without spending tape

ptouch-studio print --qr "https://example.org" "Wiki"
ptouch-studio print --barcode "ABC-12345" "Stock"
ptouch-studio print --image logo.png --artwork-right "Workshop"
ptouch-studio print --from-file shelves.txt     # one label per line

ptouch-studio status                       # loaded tape, media, readiness
ptouch-studio status --json                # for scripts
```

`ptouch-studio print --help` lists every layout option.

### Runs of labels: counters, dates, data from other software

The text may hold fields in braces. A run fills them once per label and sends all
labels as one job, so the tape is fed and cut once at the end (`--cut-each` cuts
after every label instead).

```bash
ptouch-studio print --count 20 "Rack {n:03}"                 # Rack 001 … Rack 020
ptouch-studio print --count 5 --start 100 --step 10 "{n}"    # 100, 110, … 140
ptouch-studio print "Tested {date}" "{time}"                 # today, now
ptouch-studio print "Due {date:%d.%m.%Y}"                    # strftime or Qt format

ptouch-studio print --data assets.csv "{name}" "{asset id}"  # one label per row
ptouch-studio print --data assets.csv --qr "{asset id}" "{name}"
sqlite3 -csv -header stock.db "select name, bin from parts" \
    | ptouch-studio print --data - "{name}" "Bin {bin}"       # straight from a database
jq -c '.devices[]' inventory.json | ptouch-studio print --data - "{hostname}"
```

| Field | Filled with |
|---|---|
| `{n}`, `{n:03}` | the counter (`--start`, `--step`), padded to a width if one is given |
| `{date}`, `{date:FORMAT}` | today; ISO (`2026-11-10`) unless a strftime or Qt format follows |
| `{time}`, `{time:FORMAT}` | now, `HH:mm` by default |
| `{column}` | that column of the `--data` table, matched regardless of case |
| `{{`, `}}` | literal braces |

`--data` takes CSV with a header row (comma, semicolon or tab separated) or JSON
(an array of objects, or one object per line); `-` reads standard input, which is
how spreadsheets, databases and other programs hand their rows over. A field the
table does not have stops the run before anything is printed. Every label of a run
is as long as its longest one. `--pdf` writes the whole run, one page per label,
to look at first.

The graphical interface has the same on the **Run** tab, which asks where the
labels come from: *This text* (one label), *A counter* (how many, where `{n}`
starts and its step), *A typed list* (**Type a list …**: the labels one per
line, `|` starts a new line within a label) or *A table* (**Open CSV/JSON …**,
or **Paste from spreadsheet** for copied cells, first row naming the columns;
plain lines are taken as a list). *Copies of each* repeats every label. The
rows of a list or table appear below, and ◀ ▶ under the preview page through
the labels. A list arrives in the text as the field `{label}`, so
`Room {label}` puts the same word in front of every entry.

**Insert field …** beside the text lists the fields that can be used — the counter,
date and time, and the columns of whatever is loaded — and puts the chosen one at
the cursor. A field the data does not have is named in a bar under the preview as
soon as it is typed.

**Text direction.** *Direction* in the row under the text turns the text: **across the
tape** gives the whole block a quarter turn, so its lines run from edge to edge —
sized to span the tape, a word then makes a label only a line or two long, which
suits binder spines, cable ends and wide tape. **Stacked letters** sets the
letters upright one below the other along the tape; a blank leaves a gap. With
automatic size the widest letter fills the tape, which makes long labels on wide
tape — set a size to keep them short. On the command line: `--vertical` and
`--stacked`.

**Labels for cables.** *Shape* on the **Cable** tab, with the cable's diameter
beside it, makes two kinds. A **cable wrap** winds around the cable: it is as long
as the cable is round, the text runs along the cable and repeats as often as it
fits, so it can be read from any side; around a thin cable it appears once and
shrinks to fit. A **cable flag** folds around the cable and sticks to itself: the
text at both ends, the cable's circumference blank between them. A fixed length
is the length of the whole label, so the labels of a run still share one. On the
command line: `--cable-wrap 6` and `--flag 6`, the number being the diameter in
millimeters. Checked as PDFs, not yet on a cable.

**The window**, top to bottom: a tool bar with **Print** (it says how many
labels and how many millimeters), **Save as PDF …**, **Templates**, the
preview's zoom and, at the right, what the printer reports and the tape the
label is laid out for; the preview across the full width; a row with *Comes out
as*, what the job takes off the cassette, and ◀ ▶ for the labels of a run; the
text with one row for how it looks; and four tabs - **Label** (length, a QR
code, barcode or picture, margins, frame, mirror), **Cable**, **Run** and
**Printer**. The cursor starts in the text with the example selected, so a label
is typed straight away. **Ctrl+P** or **Ctrl+Return** prints, **Ctrl+S** saves
the PDF, **Ctrl+L** opens the list of labels and **F5** asks the printer which
tape is loaded. The divider between preview and text can be dragged; its place
and the window's size are remembered. When the printer holds another tape than
the label is laid out for, a bar under the preview says so and offers **Use
loaded tape**; what is wrong with the label itself (text too long, a field
nobody fills) appears the same way. On a heat-shrink tube the tape use includes
the 23 mm of blank tube the printer feeds ahead of every job; on tape the
printer's leader comes on top of the figure shown. A run is confirmed before
printing only when it is long (more than 12 labels or half a meter).

**A frame** runs along the edge of the printable strip and stands 1 mm in from
the two ends of the label, clear of the cut; the text is sized and placed to
stay inside it.

**The preview** shows the job as it will lie on the bench: a ruler in
millimeters, the blank leader hatched, every label of a run in a row, a dashed
line with scissors where the printer cuts and a dotted one where it only scores
the tape. A click on a label of a run puts it on show. **Fit** shows the whole
strip (a long run keeps a readable height and scrolls), **1:1** the tape's real
size as near as the screen's figures allow, **+** and **−** or Ctrl with the mouse
wheel zoom. The tape and text are drawn in the cassette's colors as the printer
reports them; *Colors in the preview* on the **Printer** tab picks them by hand - needed for
heat-shrink tube, which the printer reports as white whatever its color, and
while the printer is off. On a tube the leader is the 23 mm that were measured;
on tape it is drawn at a nominal length and marked "13–24 mm", the range seen.
When the printer holds another width than the label is laid out for, that width
is outlined over the tape.

**Cutting.** *Comes out as*, under the preview, is one choice for it: **one
strip, cut once at the end**; **one strip, scored to peel apart** - the half
cut, which scores the tape but not its backing, offered where the queue has it
and never for a tube (`--no-half-cut` switches it off); **separate pieces**, cut
after every label (`--cut-each`); or **not cut**, which leaves the label in the
printer (`--no-cut`, with the warning given there). On a heat-shrink tube
*Center the text on the piece* (Label tab, `--center-on-piece`) follows a single
label with as much blank tube as the leader ahead of it. The **Printer** tab
shows what else the queue offers: *Resolution* picks one of the queue's
print resolutions (`--resolution standard|high|draft`): high is finer along the
tape and helps small text and codes. High and draft are for laminated tape only
(Brother's reference says so): with anything else in the printer the window
shows the choice grayed out and prints at the standard resolution, and the
command line refuses the option. What a queue offers differs by
model — `lpoptions -p <queue> -l` lists it — and nothing it lacks is offered or
sent.

As seen on a PT-P950NW with 12 mm tape: a job starts with a blank leader (13 to
24 mm were measured). With half cut on, the leader and the labels of a strip are
scored and peel off one by one; with it off a strip has no marks. A label cut off
on its own comes out with blank tape added when it is short. A label at 360×720
dpi printed as it should and at the same length, and so did one at the draft
resolution (360×180 dpi). Cut after every label, a run comes out as leader, half
cut, first label, full cut, next label - whether the cut count is sent as 0, as
the driver's default has it, or as 1, as Brother's reference does; 1 is what is
sent now.

Two more things the driver offers are switched off, because they did not hold up
on that printer: chain printing (the job after a chained one lost its print), and
a cut after every N labels (the printer counts the leader as a label, and
splitting the run into chained jobs fails for the reason before). Setting
`PTOUCH_EXPERIMENTAL=1` in the environment brings back `--chain` and
`--cut-every N` for anyone who wants to get to the bottom of it.

While a job is under way the status line says how far it is, and **Cancel job**
takes it out of the queue. That works for as long as CUPS still holds the job — a
printer that is switched off, a queue that is busy. Once the data is with the
printer it cannot be called back, and the window says so.

With a list or a table loaded, its rows appear below the preview. Only ticked rows
are printed (**All** and **None** set every tick at once), a click on a row shows
its label, and a double-click changes a cell — in the window only, the imported
file stays as it is. It asks before a run is printed and names
the tape it will use.

## Supported devices

Developed and verified with the **PT-P710BT** (P-touch Cube Plus) over Bluetooth.
The network link was verified with a **PT-P950NW** over Ethernet, 24 and 36 mm tape:
`ptouch-studio setup --host <address>`, or nothing at all if CUPS already has a
queue for the printer.

In principle every P-touch model works that
[printer-driver-ptouch](https://github.com/philpem/printer-driver-ptouch) supports
and that offers a serial Bluetooth connection — PT-P300BT, PT-P700, PT-P750W, PT-E550W,
PT-P900W, PT-P950NW among them. Models whose print head differs from the PT-P700
series may have different printable heights; reports are welcome.

Tape widths: 3.5 / 6 / 9 / 12 / 18 / 24 mm.

**Heat-shrink tube** (HSe 2:1: 5.8 / 8.8 / 11.7 / 17.7 / 23.6 mm) on the PT-P900
series: a loaded tube is recognized by the media type the printer reports — the
width alone says "6 mm" for a 5.8 mm tube — and laid out inside its narrower
printable strip (3.95 mm on 5.8 mm, per Brother's raster command reference). A
tube goes out without half cut and at the standard resolution. The 3:1 tubes
are named when loaded but not printed on, for lack of their reported widths.

Printed on a PT-P950NW with 5.8 mm tube (black on yellow); the other 2:1 widths
use Brother's figures and have not been on the machine. What was seen there:

- **The leader.** Every job starts with 23 mm of blank tube - what lies between
  print head and cutter. A tube has no backing to score, so nothing parts the
  leader from the label except a full cut.
- **One label** goes out without that cut: leader and label are one piece, the
  text at its far end. A 14 mm label makes a 37 mm piece. *Center the text on
  the piece* (Label tab; `--center-on-piece`) follows the label with another
  23 mm of blank tube, so the text sits in the middle.
- **Several labels in one job** come out as one strip behind a single leader,
  to be cut apart by hand - the way that wastes no tube. Cut after every label
  (*Separate pieces*; `--cut-each`), the printer severs the leader first, as a
  blank piece, and then each label: tidy pieces for 23 mm of waste per job.
- **Across the tube** the print is moved 8 dots (0.56 mm) from where the
  driver would put it: the tube does not run under the middle of the print
  head, and a centered frame came out off to one side without that.
- **Small type** loses detail on a tube: at 6 pt (letters 1.5 mm tall) parts of
  the strokes went missing; 9 to 10 pt and larger printed well.
- **Its color** is not known to the printer - a tube is reported as "white"
  whatever it is - so the preview's colors are picked by hand on the Printer tab.

A recipe for wire markers, two or twenty in one strip:

```sh
printf 'text\nDOME FEED BK/LB\nMAP LAMPS LG/OG\n' > wires.csv
ptouch-studio print --pdf wires.pdf -s 10 -m 1.5 --data wires.csv "{text}"   # look first
ptouch-studio print -s 10 -m 1.5 --data wires.csv "{text}"
```

Every label of a run is as long as its longest, so texts of similar length waste
the least. In the window the same is the **Run** tab with *A typed list*.

## How it works

The path of a label:

```
layout (Qt) → PDF with an exact page size → CUPS → rastertoptch → RFCOMM backend → printer
```

Three parts of that are not obvious:

**The status query.** Asked with `ESC i S`, the printer answers with 32 status
bytes; byte 10 is the tape width in millimeters, and there is media type, error
state and print phase alongside. It costs no tape and takes milliseconds.

**The custom CUPS backend.** None of the backends shipped with CUPS cope with
RFCOMM: `serial` expects modem control lines an RFCOMM device does not carry, and
`file` opens non-blocking, which fails here. This backend opens blocking — that is
what brings the Bluetooth connection up in the first place — and waits for the
printer to report itself finished after the last byte. Without that wait, multiple
copies lose their last label, because the connection drops while the device is
still working.

**Color emoji.** Qt happily draws them on screen, but a PDF cannot carry color
bitmap glyphs — they disappear on the way to the printer without any error. Which
characters are affected cannot be decided by code point (⚡ U+26A1 comes from the
color font, ★ U+2605 does not), nor by which fonts are installed (Qt gives an
emoji to the color font even when an outline family has the glyph), so the text
is shaped first: if any of it lands in a color font, the whole label goes out
as an image.

**Font scaling.** Qt converts point sizes against the device resolution. Scaling
the coordinate system on top of that for a 600 dpi PDF makes text come out 600/72
too large while every other measurement stays correct. Fonts are therefore defined
in device-independent pixel sizes. The [tests](tests/EngineTests.cpp) rasterise the
produced PDF and measure the ink instead of trusting the arithmetic.

More in [docs/architecture.md](docs/architecture.md).

## Troubleshooting

| Symptom | Cause and cure |
|---|---|
| "printer does not answer" or "no connection to the printer" | The device powers itself off after a while. Switching it on is enough. |
| "no access to /dev/rfcomm0" | Setup incomplete — `ptouch-studio check` names the missing step. |
| "/dev/rfcomm0 is missing" | `systemctl status ptouch-rfcomm.service` |
| "wrong RFCOMM channel" or "incomplete reply" | The port is bound to the wrong service. Run `ptouch-studio setup` again with the printer switched on. |
| Job stays in the queue | The printer was unreachable. CUPS holds the job for 300 s and prints it once the device is back. |
| Queue stopped | `cupsenable PT-Label` |
| Bluetooth notifications every few seconds | The tape check connects each time. Slow it down or switch it off under Printer → Check tape automatically. |

More in [docs/troubleshooting.md](docs/troubleshooting.md).

## Translations

The interface follows the system language. English is the source; German is
maintained alongside it. French, Spanish, Italian, Dutch and Polish are provided
as a starting point and would benefit from review by native speakers — the files
live in `translations/` and open in Qt Linguist.

Adding a language means adding it to `TRANSLATION_LANGUAGES` in `CMakeLists.txt`,
running `lupdate`, and filling in the new catalog.

## Related projects

This project stands on the shoulders of two others, and it is worth knowing both:

**[ptouch-print](https://dominic.familie-radermacher.ch/projekte/ptouch-print/)**
by Dominic Radermacher (GPL-3.0) talks to P-touch printers directly over **USB**,
without CUPS, and takes PNG images or text on the command line. It also maintains
the table of print head widths and printable tape areas that this project's
geometry now builds on — those figures come from there and are verified against
real hardware across two dozen models. None of its code is used here; the two
programs take opposite routes to the same printers.

**[brother-ptouch-label-printer-on-linux](https://github.com/HenrikBengtsson/brother-ptouch-label-printer-on-linux)**
by Henrik Bengtsson collects the practical knowledge around `ptouch-print`:
building it, udev permissions, image formats, model quirks. If your printer is
connected by USB and you prefer the command line, start there.

P-touch Studio covers what those two do not: Bluetooth, a CUPS queue, a graphical
editor, and reading the loaded tape from the printer before every print.

## License

[MIT](LICENSE). Qt 6 is linked dynamically and stays under LGPL-3.0; the AppImage
bundles the Qt libraries in replaceable form.


---

<!-- disclaimer-notice:v1 -->
## ⚖️ Haftungsausschluss / Disclaimer

> **Deutsch**
>
> Diese Software bzw. dieses Hardware-Design wird **unentgeltlich** und **„wie besehen" (as is)**
> bereitgestellt — ohne jede ausdrückliche oder stillschweigende Gewährleistung. Insbesondere
> werden **keine Eigenschaften zugesichert** und **keine Garantie** für Mängelfreiheit, Richtigkeit,
> Vollständigkeit, Aktualität, Verfügbarkeit, handelsübliche Qualität, Eignung für einen bestimmten
> Zweck oder die Nichtverletzung von Rechten Dritter übernommen. Die Nutzung erfolgt **auf eigenes
> Risiko**; die Eignung für den konkreten Einsatz ist vor der Verwendung eigenverantwortlich zu prüfen
> — das gilt besonders beim Ansteuern realer Hardware sowie in sicherheits- oder betriebskritischen
> Umgebungen.
>
> Eine Haftung des Autors für Schäden gleich welcher Art, die aus der Nutzung oder Nichtnutzbarkeit
> entstehen, ist — soweit gesetzlich zulässig — ausgeschlossen.
>
> **Unberührt** bleibt die zwingende gesetzliche Haftung: für Vorsatz und grobe Fahrlässigkeit, für
> die schuldhafte Verletzung von Leben, Körper oder Gesundheit, nach dem Produkthaftungsgesetz sowie
> aus einer ausdrücklich übernommenen Garantie. Ergänzend gelten die Haftungserleichterungen der
> §§ 521, 523, 524 BGB für die unentgeltliche Überlassung.
>
> Dies ist Freizeit-/Open-Source-Arbeit; es besteht **kein Anspruch auf Support, Wartung oder
> Weiterentwicklung**, und das Projekt kann jederzeit geändert oder eingestellt werden. Genannte
> Produkt- und Markennamen gehören ihren jeweiligen Inhabern; es besteht **keine Verbindung zu,
> Billigung durch oder Partnerschaft mit** diesen Unternehmen.

> **English**
>
> This software / hardware design is provided **free of charge** and **"as is"**, without warranty of
> any kind, express or implied. In particular, **no warranties and no guaranteed characteristics** are
> given — including, without limitation, merchantability, fitness for a particular purpose, correctness,
> accuracy, completeness, availability, or non-infringement. **Use is at your own risk**; you are
> responsible for verifying suitability for your intended use before relying on it, especially when
> driving real hardware or in safety- or mission-critical environments.
>
> To the maximum extent permitted by applicable law, the author shall **not be liable** for any damages
> whatsoever arising from the use of, or inability to use, this work.
>
> Mandatory statutory liability remains **unaffected** (under German law: liability for intent and gross
> negligence, for culpable injury to life, body or health, under the Product Liability Act, and from any
> expressly given guarantee).
>
> This is a hobby / open-source project with **no obligation of support, maintenance or further
> development**, and it may be changed or discontinued at any time. All product and brand names are the
> property of their respective owners; this project is **not affiliated with, endorsed, or sponsored by**
> them.

The applicable open-source license (see [`LICENSE`](./LICENSE)) governs use, reproduction and
distribution. In case of any conflict between this notice and the `LICENSE`, the `LICENSE` prevails.
