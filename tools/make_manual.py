# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Drelva Audio
"""Build docs/Drelva-Vave-Manual.pdf.

Interactive: a contents page whose entries are links, the PDF's bookmarks (outline) for every section and
machine, and every "section N" in the text links to that section.

Screens are taken from the emulator build (tools/shot.mjs), so run tools/build-emu.sh first.
Needs Python with reportlab, numpy and Pillow, and node on the PATH.

  python tools/make_manual.py
"""
import os
import re
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image
from reportlab.lib import colors
from reportlab.lib.enums import TA_CENTER
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (BaseDocTemplate, Flowable, Frame, Image as RLImage, KeepTogether, PageBreak,
                                PageTemplate, Paragraph, Spacer, Table, TableStyle)
from reportlab.platypus.tableofcontents import TableOfContents

ROOT = Path(__file__).resolve().parent.parent
SHOTS = ROOT / "build" / "manual"
OUT = ROOT / "docs" / "Drelva-Vave-Manual.pdf"

INK = colors.HexColor("#14181d")
DIM = colors.HexColor("#5b6675")
RULE = colors.HexColor("#c9d0d9")
LIME = colors.HexColor("#5f8a2a")       # the house lime, darkened to read on paper
PAPER_LIME = colors.HexColor("#eef5e3")
NOTE = colors.HexColor("#fff6dd")

pdfmetrics.registerFont(TTFont("Michroma", str(ROOT / "assets" / "Michroma-Regular.ttf")))

S = {
    "title": ParagraphStyle("title", fontName="Michroma", fontSize=30, leading=36, textColor=INK),
    "sub": ParagraphStyle("sub", fontName="Helvetica", fontSize=12, leading=17, textColor=DIM),
    "h1": ParagraphStyle("h1", fontName="Michroma", fontSize=15, leading=20, textColor=INK, spaceBefore=6, spaceAfter=6),
    "h2": ParagraphStyle("h2", fontName="Michroma", fontSize=10.5, leading=14, textColor=LIME, spaceBefore=10, spaceAfter=4),
    "body": ParagraphStyle("body", fontName="Helvetica", fontSize=9.5, leading=13.5, textColor=INK, spaceAfter=5),
    "cell": ParagraphStyle("cell", fontName="Helvetica", fontSize=8.6, leading=11.2, textColor=INK),
    "cellb": ParagraphStyle("cellb", fontName="Helvetica-Bold", fontSize=8.6, leading=11.2, textColor=INK),
    "head": ParagraphStyle("head", fontName="Helvetica-Bold", fontSize=8, leading=10, textColor=DIM),
    "note": ParagraphStyle("note", fontName="Helvetica", fontSize=8.8, leading=12.2, textColor=INK),
    "toc_title": ParagraphStyle("toc_title", fontName="Michroma", fontSize=18, leading=24, textColor=INK, spaceAfter=10),
    "toc1": ParagraphStyle("toc1", fontName="Helvetica-Bold", fontSize=10, leading=14.5, textColor=INK, leftIndent=0),
    "toc2": ParagraphStyle("toc2", fontName="Helvetica", fontSize=8.4, leading=11, textColor=DIM, leftIndent=14),
    "cap": ParagraphStyle("cap", fontName="Helvetica", fontSize=7.8, leading=10, textColor=DIM, alignment=TA_CENTER),
}


# ---------------------------------------------------------------- screenshots
BREAKS_WASM = ROOT / "build" / "emu-breaks" / "drelva-vave.wasm"   # tools/build-emu.sh --breaks


def shot(name, *actions):
    SHOTS.mkdir(parents=True, exist_ok=True)
    raw = SHOTS / f"{name}.rgb565"
    env = dict(os.environ)
    if name.startswith("brk_"):                  # the Breaks OS's machines: its own emulator build
        env["DV_WASM"] = str(BREAKS_WASM)
    subprocess.run(["node", str(ROOT / "tools" / "shot.mjs"), str(raw), *actions], check=True, env=env)
    data = np.fromfile(raw, dtype=">u2").reshape(240, 240)
    rgb = np.stack([(data >> 11) * 255 // 31, ((data >> 5) & 63) * 255 // 63, (data & 31) * 255 // 31], -1).astype(np.uint8)
    png = SHOTS / f"{name}.png"
    Image.fromarray(rgb).resize((720, 720), Image.NEAREST).save(png)
    return png


def picture(name, *actions, size=44 * mm):
    return RLImage(str(shot(name, *actions)), width=size, height=size)


def captioned(image, text):
    return Table([[image], [Paragraph(text, S["cap"])]], style=TableStyle(
        [("ALIGN", (0, 0), (-1, -1), "CENTER"), ("TOPPADDING", (0, 0), (-1, -1), 1), ("BOTTOMPADDING", (0, 0), (-1, -1), 1)]))


# --------------------------------------------------------------------- pieces
XREF = re.compile(r"\b([Ss]ection) (\d+)\b")


def xref(text):
    """Every "section N" becomes a link to that section (its bookmark is secN)."""
    return XREF.sub(lambda m: '<a href="#sec%s" color="#5f8a2a"><u>%s %s</u></a>' % (m.group(2), m.group(1), m.group(2)), str(text))


def p(text):
    return Paragraph(xref(text), S["body"])


def table(rows, widths, header=True):
    data = [[Paragraph(xref(c), S["head"] if header and r == 0 else S["cellb"] if i == 0 else S["cell"])
             for i, c in enumerate(row)] for r, row in enumerate(rows)]
    style = [("VALIGN", (0, 0), (-1, -1), "TOP"), ("LINEBELOW", (0, 0), (-1, -1), 0.4, RULE),
             ("TOPPADDING", (0, 0), (-1, -1), 3), ("BOTTOMPADDING", (0, 0), (-1, -1), 3),
             ("LEFTPADDING", (0, 0), (-1, -1), 3), ("RIGHTPADDING", (0, 0), (-1, -1), 5)]
    if header:
        style.append(("LINEBELOW", (0, 0), (-1, 0), 0.8, DIM))
    return Table(data, colWidths=[w * mm for w in widths], style=TableStyle(style), repeatRows=1 if header else 0)


def note(text, colour=NOTE):
    return Table([[Paragraph(xref(text), S["note"])]], colWidths=[170 * mm], style=TableStyle(
        [("BACKGROUND", (0, 0), (-1, -1), colour), ("BOX", (0, 0), (-1, -1), 0.4, RULE),
         ("LEFTPADDING", (0, 0), (-1, -1), 8), ("RIGHTPADDING", (0, 0), (-1, -1), 8),
         ("TOPPADDING", (0, 0), (-1, -1), 6), ("BOTTOMPADDING", (0, 0), (-1, -1), 6)]))


DEVICE = "<b>On the device.</b> "


def machine(title, name, actions, intro, pages, extra):
    """One machine: text and its screen side by side, then the pages table."""
    left = [Paragraph(title, S["h2"]), p(intro)] + [p(e) for e in extra]
    top = Table([[left, picture(name, *actions)]], colWidths=[122 * mm, 48 * mm],
                style=TableStyle([("VALIGN", (0, 0), (-1, -1), "TOP"), ("LEFTPADDING", (0, 0), (-1, -1), 0),
                                  ("RIGHTPADDING", (0, 0), (0, 0), 8), ("RIGHTPADDING", (1, 0), (1, 0), 0)]))
    rows = [["Page", "KNOB 1", "KNOB 2", "KNOB 3", "KNOB 4"]] + pages
    return KeepTogether([Mark(title), top, Spacer(1, 3), table(rows, [22, 37, 37, 37, 37]), Spacer(1, 8)])


class Mark(Flowable):
    """Takes no room: where a machine starts, for its bookmark and contents line (ManualDoc)."""

    def __init__(self, title):
        super().__init__()
        self.title = title

    def wrap(self, aw, ah):
        return 0, 0

    def draw(self):
        pass


class Panel(Flowable):
    """The FM-1 panel in the emulator's 1000 x 640 layout, with the Drelva Vave function of each control."""

    def __init__(self, width):
        super().__init__()
        self.width, self.height = width, width * 0.64

    def draw(self):
        c, k = self.canv, self.width / 1000.0

        def box(x, y, w, h, r=6, fill=None, stroke=RULE):
            c.setStrokeColor(stroke)
            c.setFillColor(fill or colors.white)
            c.roundRect(x * k, self.height - (y + h) * k, w * k, h * k, r * k, stroke=1, fill=1)

        def text(x, y, s, size=5.6, font="Helvetica", colour=INK):
            c.setFont(font, size)
            c.setFillColor(colour)
            c.drawCentredString(x * k, self.height - y * k, s)

        c.setLineWidth(0.6)
        box(0, 0, 1000, 640, 28, colors.HexColor("#f4f6f8"), DIM)
        box(300, 44, 236, 236, 20, colors.HexColor("#1b1f25"), INK)
        text(418, 150, "SCREEN", 7, "Michroma", colors.white)
        text(418, 172, "240 x 240", 5.5, "Helvetica", colors.HexColor("#aab3bf"))
        knobs = [(105, 100, "MASTER", "volume"), (215, 100, "SELECT", "page / preset slot"),
                 (105, 205, "PRESETS", "track level"), (215, 205, "ALGORITHM", "tempo")]
        knobs += [(610 + i * 104, 100, f"KNOB {i + 1}", f"parameter {i + 1}") for i in range(4)]
        for x, y, name, does in knobs:
            c.setStrokeColor(DIM)
            c.setFillColor(colors.white)
            c.circle(x * k, self.height - y * k, 22 * k, stroke=1, fill=1)
            text(x, y - 32, name, 5, "Helvetica", DIM)
            text(x, y + 40, does, 5.8, "Helvetica-Bold", LIME)
        buttons = [(72, 268, 82, 38, "OCT-", "track back"), (170, 268, 82, 38, "OCT+", "track on")]
        for i, (name, does) in enumerate(zip(["FX", "SCL", "ENV", "LFO", "EDIT", "GLO"],
                                             ["delay throw", "reverb throw", "sweep", "roll", "keys", "mixer"])):
            buttons.append((582 + i * 63, 174, 54, 48, name, does))
        for i, (name, does) in enumerate(zip(["HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC"],
                                             ["tracks (hold)", "presets", "master", "action", "start/stop", "machine"])):
            buttons.append((582 + i * 63, 236, 54, 48, name, does))
        for x, y, w, h, name, does in buttons:
            box(x, y, w, h, 7)
            text(x + w / 2, y + h / 2 - 4, name, 4.8, "Helvetica", DIM)
            text(x + w / 2, y + h / 2 + 11, does, 5, "Helvetica-Bold", LIME)
        pitch = (928 - 24) / 16
        kw = pitch * 0.78
        for i in range(16):
            box(48 + i * pitch + (pitch - kw) / 2, 340 + 270 * 0.43, kw, 270 * 0.52, 20)
        for a in [0, 1, 2, 4, 5, 7, 8, 9, 11, 12, 14]:
            box(48 + (a + 1) * pitch - kw / 2, 340 + 270 * 0.06, kw, 270 * 0.33, 20, colors.HexColor("#e3e7ec"))
        text(500, 628, "KEYS: go to the selected track's machine (transpose, gate). The first C plays a pattern as written.",
             5.8, "Helvetica-Bold", LIME)
        text(500, 640, "HOME held: the first six white keys choose tracks 1 to 6, the first six black keys mute them.",
             5.8, "Helvetica-Bold", LIME)


# ----------------------------------------------------------------------- pages
class ManualDoc(BaseDocTemplate):
    """Each h1 and h2 becomes a bookmark (the PDF's outline) and a contents entry that links to it."""

    def afterFlowable(self, flowable):
        if isinstance(flowable, Mark):
            text, level = re.sub(r"<[^>]+>", "", flowable.title), 1
        elif isinstance(flowable, Paragraph) and flowable.style.name in ("h1", "h2"):
            text, level = flowable.getPlainText(), 0 if flowable.style.name == "h1" else 1
        else:
            return
        m = re.match(r"(\d+)\.", text)
        key = "sec" + m.group(1) if level == 0 and m else "m%d_%s" % (self.page, re.sub(r"\W+", "", text))
        self.canv.bookmarkPage(key)
        self.canv.addOutlineEntry(text, key, level=level, closed=False)
        self.canv.showOutline()
        self.notify("TOCEntry", (level, text, self.page, key))


def page_frame(canvas, doc):
    canvas.saveState()
    canvas.setFont("Michroma", 7)
    canvas.setFillColor(DIM)
    canvas.drawString(20 * mm, 12 * mm, "DRELVA VAVE")
    canvas.drawRightString(190 * mm, 12 * mm, str(doc.page))
    canvas.setStrokeColor(RULE)
    canvas.line(20 * mm, 16 * mm, 190 * mm, 16 * mm)
    canvas.restoreState()


def build():
    story = []
    add = story.append
    PLAY = ["b12"]

    # ---- cover
    add(Spacer(1, 40 * mm))
    add(Paragraph("DRELVA VAVE", S["title"]))
    add(Spacer(1, 4))
    add(Paragraph("Six machines, one screen. A Drelva Audio instrument for the M-VAVE FM-1.", S["sub"]))
    add(Spacer(1, 10 * mm))
    add(Table([[picture("cover_a", *PLAY, "t1", "r3.3", size=54 * mm), picture("cover_b", *PLAY, "t2", "r3.25", size=54 * mm),
                picture("cover_c", *PLAY, "b10", "r3.3", size=54 * mm)]], colWidths=[57 * mm] * 3))
    add(Spacer(1, 10 * mm))
    add(note("<b>Where this stands (27 November 2026).</b> Drelva Vave runs on the FM-1; the screens in this manual "
             "are taken from its browser emulator, which runs the same code. Parts marked <b>On the device</b> are "
             "designed and have their setting but have not all been checked on the hardware yet; they will be "
             "completed after those tests."))
    add(Spacer(1, 6 * mm))
    add(p("Operating manual. Drelva Audio, 2026."))
    add(PageBreak())

    # ---- contents (each line links to its page; the PDF's bookmarks hold the same)
    add(Paragraph("Contents", S["toc_title"]))
    toc = TableOfContents()
    toc.levelStyles = [S["toc1"], S["toc2"]]
    toc.dotsMinLevel = 0
    add(toc)
    add(Spacer(1, 6 * mm))
    add(note("Tap any line to go there. Every <b>section</b> reference in the text is a link too, and your PDF reader's "
             "bookmarks list every section and machine.", PAPER_LIME))
    add(PageBreak())

    # ---- 1
    add(Paragraph("1. What it is", S["h1"]))
    add(p("Drelva Vave turns the FM-1 into a six-track techno instrument. Each track holds one <b>machine</b>: a "
          "sound engine with its own sequencer or pattern, playing by itself in time with the clock. You shape it "
          "with the four knobs under the screen, one page of four parameters at a time."))
    add(table([
        ["Part", "What it does"],
        ["6 tracks", "One machine each. Every track has its own level, mute, and sends to the delay and the reverb."],
        ["13 machines", "Bleeps, Elastico, Liga, Mini Atlantis, Perc Box, Phrase Box, Prisma, Pulsar, Sismo Box, Stab Box, Swarm Engine, Textura, Umbra. Any machine can "
                       "be loaded on any track; each exists once."],
        ["Master", "Tempo-synced delay, reverb, chorus/flanger/phaser, a tuned resonator, a bus compressor, "
                   "a one-knob filter and a drive on the stereo mix."],
        ["Presets", "8 slots. A preset holds everything: which machine is on each track, every parameter, the mix, "
                    "the master and the tempo."],
        ["Clock", "Its own tempo (60 to 200 BPM), or it follows incoming MIDI clock."],
        ["USB audio", DEVICE + "Each track on its own channel, dry, plus the stereo mix with the effects."],
    ], [28, 142]))
    add(Spacer(1, 4))
    add(p("Tracks when you switch on: 1 Sismo Box, 2 Bleeps, 3 Textura, 4 Swarm Engine, 5 Umbra, 6 Liga. Elastico, "
          "Mini Atlantis, Perc Box, Phrase Box, Prisma, Pulsar and Stab Box are not on a track at first; load them where you want them "
          "(section 5)."))
    add(p("<b>Two OSes.</b> At power-on the <b>DRELVA OS</b> menu asks which to start: <b>VAVE OS</b> (all of this "
          "manual) or <b>BREAKS OS</b>. OCT- and OCT+ or SELECT choose, PLAY starts at once, else the one marked starts "
          "when the green ring around its name has run out (3 s); the choice is kept, and each OS has its own presets, settings and machines. BREAKS starts at 86 "
          "BPM with its own six machines: 1 Breaks, 2 Reese, 3 Atmos, 4 Hoover; Keys and FX load from REC (section 7). "
          "None of them is shared with VAVE OS."))
    add(p("The switch-on settings are tuned to work together as techno at 134 BPM: everything sits in G (the kick "
          "at G1, the bleeps on G, the haze and the swarm on G minor), the kick is the loudest thing, "
          "and the Master ducks the other tracks on every beat. Load Phrase Box on a track to mark "
          "every 8 bars with a transition and drop FX shots in between."))

    # ---- 2
    add(Paragraph("2. The panel", S["h1"]))
    add(p("The names printed on the FM-1 belong to its original firmware. In grey: the printed name. "
          "In green: what the control does in Drelva Vave."))
    add(Panel(170 * mm))
    add(Spacer(1, 6))
    add(table([
        ["Control", "Does", "While PRESETS is open"],
        ["PLAY", "Start and stop. Starting always begins every pattern from its first step.", "the same"],
        ["FX SCL ENV LFO", "Throws, while held (let go: back to normal; never stored in a preset). FX: the selected track all the way into the delay. SCL: into the reverb, swelling past the knob's top. From MASTER or SYSTEM both throw every track. ENV: a high-pass sweep on the whole mix, rising over a bar. LFO: a roll, the mix repeating the 1/16 that starts next, down to a 1/32 after a bar (below about 91 BPM, as in BREAKS OS, it starts at a 1/32). They light while held. The roll acts on the mix only: the USB stems stay dry.", "-"],
        ["EDIT", "KEYS on a synth track (Bleeps, Elastico, Liga, Mini Atlantis, Prisma, Pulsar, Stab Box, Umbra): its sequencer stops and the keys play it; the track's recorded lane plays back. Again: back to the sequencer. On other machines the top line says NO KEYS. See section 4.", "-"],
        ["GLO", "Opens the MIXER: the six tracks side by side, each a column of segments (its level, a white cap on top) and its meter beside it. KNOB 1 to 4 set the levels of four of them, marked K1 to K4 in the knobs' colours: tracks 1 to 4, or turn SELECT for tracks 3 to 6. HOME + a track button mutes it (grey, M). GLO again, REC, SAVE or ARP closes it.", "-"],
        ["ARP", "Master section. Again: System. Again: back to the track you were on.", "-"],
        ["SELECT", "Previous / next page of what is selected.", "Pick the slot, 1 to 8"],
        ["OCT- / OCT+", "Previous / next track: 1 to 6, then Master and System.", "OCT- closes; OCT+ loads the slot"],
        ["KNOB 1 to 4", "The four parameters shown on the page. Turn fast to move in bigger steps.", "the same"],
        ["ALGORITHM", "Tempo, 60 to 200 BPM. While an outside clock is followed (EXT): NUDGE, a millisecond a detent, clockwise later, the other way earlier, -40 to +40 ms (the top line shows it; it is the clock OFFSET of System, kept when the transport stops).", "the same"],
        ["PRESETS", "Level of the selected track.", "the same"],
        ["SEQ", "The machine's action: a new pattern, or a hit (see each machine). In KEYS: REC on / off; with HOME held: clear the lane.", "-"],
        ["SAVE", "Opens Presets.", "Stores into the slot and closes"],
        ["HOME", "Held: the keys choose the tracks. The first six white keys (F G A B C D from the left) are tracks 1 to 6, the first six black keys mute or unmute them. While HOME is held they light: the tracks white (the selected one blinks), the muted ones' black keys. Held with SEQ in KEYS: clear the lane.", "-"],
        ["REC", "Opens the MACHINE menu of the track: SELECT or a knob moves through every machine of the OS (one on another track is greyed, with its track number, and passed over); REC or SEQ loads it, OCT- closes.", "-"],
        ["MASTER", "Output volume.", "the same"],
        ["Keys", "Sent to the selected track's machine.", "the same"],
    ], [38, 82, 50]))

    # ---- 3
    add(Paragraph("3. The screen", S["h1"]))
    screen = picture("screen", *PLAY, "t1", "r3.3", size=62 * mm)
    add(Table([[screen, table([
        ["Area", "Shows"],
        ["Top line", "Name of the selected machine. Right: tempo. <b>BPM</b> means its own clock; <b>EXT</b> in green "
                     "means it is following an outside clock and the number is the measured tempo. Left of it the battery: three bars; full and green on USB power; the last bar blinks when it runs low. After a preset is "
                     "stored or loaded the name is replaced for a moment by SAVED, LOADED or EMPTY; EDIT and SEQ in KEYS show "
                     "KEYS, SEQUENCER, REC, REC OFF or LANE CLEARED."],
        ["Scanner", "Under the top line: the bar, its four beats marked (each flashes as it starts); a light runs along it with the playing position."],
        ["Rail", "Left: the six tracks stacked, each a cell that fills with its level (its peak a white line), the number on top. "
                 "The selected one is framed in green with a tongue into the picture. <b>M</b>: muted. All cells green: Master or "
                 "System is selected. A green corner by the number: the track plays from the keys (KEYS); white: and REC is on."],
        ["Picture", "The middle of the screen: the machine's own animation, drawn from what it plays (see each machine)."],
        ["Page line", "Page name, one dot per page (the lit one is where you are), and the track's level."],
        ["Four knobs", "The parameters of KNOB 1 to 4, each in its knob's colour (1 green, 2 cyan, 3 violet, 4 amber): "
                       "name, value, and a line lit up to the value with a glowing head (from the middle for one that goes "
                       "below zero). Turning a knob shows its value large over the picture for a second, in a ring of its colour."],
    ], [22, 80], header=True)]], colWidths=[66 * mm, 104 * mm], style=TableStyle([("VALIGN", (0, 0), (-1, -1), "TOP")])))

    # ---- 4
    add(Paragraph("4. Playing", S["h1"]))
    add(table([
        ["To", "Do this"],
        ["Start", "Press PLAY. All machines start together on step 1."],
        ["Work on a track", "Hold HOME and press its white key (the first six from the left: tracks 1 to 6), or OCT- / OCT+ for the one before or after."],
        ["Change the sound", "Turn KNOB 1 to 4. SELECT moves through the machine's pages."],
        ["Mute", "Hold HOME and press the track's black key (the first six black keys, in order). Again to unmute."],
        ["Throw", "Hold FX (delay), SCL (reverb), ENV (sweep) or LFO (roll) for as long as you want it; let go and it is gone."],
        ["Set a level", "Turn PRESETS for the selected track, or use LEVEL on its MIX page."],
        ["Change tempo", "Turn ALGORITHM. Following an outside clock, ALGORITHM nudges the FM-1 against it instead: turn until its kick sits with the master's."],
        ["Get a new pattern", "Press SEQ on Elastico, Mini Atlantis or Sismo Box. On Stab Box, SEQ fires a hit; on Phrase Box, a random FX shot (its keys play each shot)."],
        ["Change key", "Select a melodic track and press a key. The first C (eighth key from the left) is the "
                       "pattern as written; other keys move it up or down by semitones. (On the two "
                       "STAGE pages of Mini Atlantis the white keys pick a stage instead; on Elastico, Perc Box, Sismo Box, "
                       "Stab Box and Bleeps the keys edit the steps.)"],
        ["Play it yourself", "On Bleeps, Elastico, Liga, Mini Atlantis, Prisma, Pulsar, Stab Box or Umbra (in BREAKS OS: Atmos, Hoover, Keys or Reese) press EDIT: the "
                             "sequencer stops (the track shows <b>K</b>, EDIT lights) and the keys play the machine, "
                             "also while stopped. The G in the middle (the fifteenth key from the left) is the "
                             "machine's home note, in its own register; ROOT or TUNE still move it. The last key "
                             "pressed sounds; let it go and the highest key still held takes over. On Stab Box, Keys and Atmos a key "
                             "plays the chord on that note. EDIT again: the sequencer comes back."],
        ["Mix the six", "Press GLO: the MIXER. KNOB 1 to 4 are the levels of tracks 1 to 4; turn SELECT and they set tracks 3 to 6. GLO again closes it."],
        ["Record a line", "In KEYS, start with PLAY and press SEQ (REC, SEQ lights, the track shows <b>R</b>). What you play lands "
                          "on the nearest 1/16 of a one-bar lane, over what was there, with the length you held it; "
                          "it plays back every bar. A key held keeps the voice and the lane waits. SEQ again: REC "
                          "off. HOME + SEQ clears the lane. Presets keep KEYS and the lanes."],
    ], [38, 132]))
    add(Spacer(1, 4))
    add(note("Each machine keeps what it is doing when you look at another track. Knobs only ever act on what the "
             "screen shows.", PAPER_LIME))

    # ---- 5
    add(Paragraph("5. The MIX page and loading machines", S["h1"]))
    add(Table([[[p("After a track's own pages come <b>FILTER</b> and <b>MIX</b>, the same on all six. FILTER: "
                   "TYPE (Off, Low, High, Band, Notch), CUTOFF (20 Hz to 20 kHz), RESO. It filters the machine before "
                   "its level, so the USB track output is filtered too; Off costs nothing. MIX:"),
                 table([
                     ["Knob", "Does"],
                     ["LEVEL", "Track level (the same value PRESETS turns)."],
                     ["DELAY", "How much of the track goes to the master delay."],
                     ["REVERB", "How much goes to the master reverb."],
                     ["MOD", "How much goes to the master's MOD (chorus, flanger or phaser). MOD is a return: only "
                            "the tracks that send to it are modulated, so the beat can stay dry."],
                 ], [22, 96]),
                 Spacer(1, 4),
                 p("<b>Loading a machine:</b> press <b>REC</b>. The MACHINE menu lists every machine of the OS; SELECT or "
                   "any knob moves, REC or SEQ loads, OCT- closes. A machine on another track is greyed with its "
                   "track number and passed over, so it is never taken from that track."),
                 Spacer(1, 4),
                 p("Each machine exists once. If you load a machine that another track is holding, the two tracks "
                   "<b>change places</b>: the other track gets the machine you had. Nothing is lost, and every "
                   "machine keeps its settings while it is not on a track."),
                 p("Order on the dial: NONE, ELAST, ATLANT, PERC, PHRASE, SISMO, STAB, SWARM, TEXTUR.")],
                picture("mix", *PLAY, "t3", "e0:20", "r2")]], colWidths=[122 * mm, 48 * mm],
              style=TableStyle([("VALIGN", (0, 0), (-1, -1), "TOP"), ("LEFTPADDING", (0, 0), (-1, -1), 0),
                               ("RIGHTPADDING", (0, 0), (0, 0), 8)])))
    add(PageBreak())

    # ---- 6
    add(Paragraph("6. The machines", S["h1"]))
    add(p("In alphabetical order. Each table lists the pages in the order OCT+ reaches them; MIX always comes after."))

    add(machine("Bleeps", "bleeps", PLAY + ["t2", "r3.3"],
                "Techno bleeps, from the Drelvarom program. A pure sine that drops onto each note from up to two "
                "octaves above (P.ENV, over P.DEC), a soft low-pass (TONE) and a decay, into its own echo locked to "
                "the tempo, with a dark feedback path. The sine is never restarted and each note rises over about "
                "a millisecond from where the last one is, so notes that overlap do not click. Played by an "
                "eight-stage sequencer in the manner of the ML-185. On track 2 at switch-on, in G (ROOT 7); SEQ patterns "
                "circle the root.",
                [["SEQ", "STAGES how many play", "SCALE Phrygian, Minor, Fifths, Roots", "OCTS 1 or 2",
                  "SEED which pattern"],
                 ["VOICE", "P.ENV pitch drop, semitones", "P.DEC how fast it drops", "DECAY", "TONE"],
                 ["ECHO", "ECHO level", "TIME 1/16, 1/8, 3/16, 1/4", "FEEDBK repeats", "ROOT transpose"],
                 ["MOVE", "MOVE how far TONE and DECAY breathe (16 bars) and the echo swells (8 bars)",
                  "VARY how many notes jump an octave or play as a ghost on each pass", "-", "-"],
                 ["STEP", "STEP which stage to edit", "PITCH of that stage", "LENGTH 1 to 8 pulses",
                  "GATE Rest, Single, Multi, Hold"]],
                ["<b>Stages:</b> SINGLE plays one note on the first pulse, MULTI one on every pulse, HOLD one long "
                 "note, REST none. Accented stages (rolled by SEQ) ring longer and louder. The figure never plays "
                 "the same twice: MOVE and VARY change how it sounds, not the stored pattern; the first stage never varies.",
                 "<b>Picture:</b> the stages as rays from the middle, as long as their pitch (a dim ray: REST), their pulses as beads; "
                 "the stage playing bright. Every note fires a spark that drifts out along a spiral with its echoes. <b>SEQ:</b> a new pattern. "
                 "<b>Keys</b>, on every page: the first eight white keys pick the stage (shown on STEP); the black keys set its gate (REST, SINGLE, MULTI, HOLD) and the fifth switches its ACCENT. The white keys light the stages that sound, the stage playing blinks through; the black keys light the chosen stage's gate and accent. ROOT moves the key. With EDIT (KEYS, section 4) the keys play it instead."]))

    add(machine("Elastico", "elastico", PLAY + ["t3", "b13", "e0:-7", "b13", "r3.25"],
                "The elastic voice of Parkoid without its click, for hypnotic lines. An FM pair into a filter, "
                "bent by a spring: every note plucks the spring, and its swing stretches the pitch and, with "
                "FLEX, the brightness, then snaps back and settles. The spring starts from rest and is pushed, "
                "so the pitch leaves the note smoothly instead of jumping, and the level fades in over SOFT: "
                "that is why it does not click. It is played by two notes on sixteen steps, edited on the keys.",
                [["ELASTIC", "STRETCH how far the pitch swings, in semitones; negative swings down first",
                  "SPEED how fast the spring swings", "DAMP how soon it comes to rest", "FLEX how much the swing "
                  "also opens the tone"],
                 ["TONE", "RATIO of the FM pair: 0.5 to 7", "INDEX FM amount", "FOLD wavefolder", "CUTOFF"],
                 ["SHAPE", "SOFT attack, from sharp to 60 ms", "DECAY", "RESO", "GLIDE between notes"],
                 ["MOVE", "DRIFT slow change of FM amount and filter", "RATE of the drift: 4, 8, 16 or 32 bars",
                  "TUNE semitones", "-"],
                 ["NOTES", "INTERVAL of NOTE 2 above NOTE 1, -12 to +24 semitones", "LENGTH steps that play, 1 to 16",
                  "DIV a step is 1/16, 1/8 or 1/4", "GATE note length, % of a step"]],
                ["<b>Keys:</b> the step editor, on every page. The sixteen white keys, F3 to G5, are the sixteen "
                 "steps; the first three black keys choose what a white key switches: NOTE 1 (the root), NOTE 2 "
                 "(the root plus INTERVAL) or ACCENT (a harder pluck of the spring); the fourth CLEARs that layer. "
                 "A step plays one note: switching NOTE 2 on a NOTE 1 step changes it. The keys light the chosen "
                 "layer's steps, the step playing blinks through. TUNE moves both notes. With EDIT (KEYS, section 4) the keys play it instead.",
                 "<b>SEQ</b> rolls a new figure: five to seven hits, mostly the root, the second note once or "
                 "twice, an accent on the downbeat. Edit it afterwards; presets keep the steps."]))
    add(note("<b>Reading the picture.</b> A string across the screen with the sixteen steps as beads on it: NOTE 1 "
             "hangs below the string (green), NOTE 2 above (cyan), an accent white, the step playing glows. Each note "
             "plucks the string, which bends with the spring; two ghost strings trail its swing. Past LENGTH it is dim.", PAPER_LIME))
    add(Spacer(1, 4))
    add(note("<b>Starting points.</b> Rubber: STRETCH 9, SPEED 45, DAMP 40. Slow wobble under the beat: SPEED 15, "
             "DAMP 20. A tight zip: STRETCH 18, SPEED 80, DAMP 75. Falling instead of rising: negative STRETCH. "
             "For a figure that slides against the bar, set LENGTH to 7 or 13. INTERVAL 12 is the octave jump; "
             "3 or 7 for a darker turn.", PAPER_LIME))
    add(Spacer(1, 8))

    add(machine("Liga", "liga", PLAY + ["t4", "b1", "b1", "r6.3"],
                "Struck metal, dark and futuristic, with no drone and no distortion. Five tuned resonators are struck "
                "by a click and a burst of noise; their ratios bend from a stretched harmonic series through a steel "
                "bar to a plate whose modes crowd together and beat. Each strike can dive onto its note from above "
                "(a zap), some steps roll into ratchets, and a soft haze keeps the metal singing between the hits. "
                "On track 6 at switch-on.",
                [["LIGA", "STRUCT tuned (0), bar (50), plate (100)", "DECAY how long it rings (60 ms to 2 s; the high modes shorter)",
                  "BRIGHT the strike and the top modes", "NOISE the noise in the strike and the grain above it"],
                 ["MOTION", "DIVE how far each strike drops onto its note (up to two octaves)", "SWEEP how far STRUCT slides over eight bars",
                  "ROLL how many steps become ratchets of 2 to 4 strikes", "HAZE the metal singing softly between the hits"],
                 ["LINE", "SEED which line", "SPREAD how often a strike leaves the root for a neighbour",
                  "DENSITY how many of the sixteen steps strike (4 to 16)", "ACCENT how much the accents stand out"]],
                ["<b>SEQ:</b> the next seed. <b>Keys:</b> transpose (the G in the middle plays it as written, G3); "
                 "with EDIT (KEYS, section 4) the keys strike it. It follows Swarm Engine's chord. A track is mono: "
                 "the width comes from the master's reverb.",
                 "<b>Picture:</b> a lattice: five polygons, one per mode, turning at their own rates and flaring as their "
                 "mode rings, crowded together towards the plate; the line on an outer ring, a bar per strike sized by "
                 "its accent, stacked for a ratchet, the step playing white."]))

    add(machine("Mini Atlantis", "atlantis", PLAY + ["t3", "b13", "e0:-6", "b13"] + ["k4", "r3.3"],
                "A mono synth in the SH-101 mould (saw, pulse, sub and noise into a 12 dB low-pass, one envelope, "
                "one LFO) played by an eight-stage sequencer in the manner of the ML-185. Each stage has a pitch, "
                "a number of clock pulses it lasts (1 to 8) and a gate mode, so the rhythm comes from pulse counts "
                "and gate modes, not from a grid, and the pattern is as long as its pulses add up to. Not on a "
                "track at switch-on; load it with REC (the MACHINE menu).",
                [["PLAY", "CUTOFF", "RESO", "ENV filter envelope amount", "DECAY"],
                 ["STAGE", "STAGE which stage you are editing, 1 to 8", "PITCH semitones, -12 to +24",
                  "PULSES how long the stage lasts, 1 to 8", "GATE Rest, Single, Multi, Hold"],
                 ["STAGE 2", "STAGE", "SLIDE the note glides in, legato", "ACCENT", "SKIP the stage is passed over"],
                 ["SEQ", "LAST how many stages play, 1 to 8", "MODE Fwd, Rev, Pend, Random, Drunk",
                  "DIV a pulse is 1/16, 1/8 or 1/4", "GATE note length, % of a pulse"],
                 ["GEN", "SCALE minor, Phrygian, Dorian, pentatonic, acid, fifths", "OCTS 1 or 2",
                  "SLIDE % chance per stage", "ACCENT% chance per stage"],
                 ["VCO", "TUNE semitones", "FINE cents", "PW pulse width", "SUB -1 oct, -2 oct, -2 oct pulse"],
                 ["MIXER", "SAW", "PULSE", "SUB", "NOISE"],
                 ["ENV", "ATTACK", "DECAY", "SUS", "REL"],
                 ["MOD", "GLIDE time", "GL ON slid stages only, or always", "VCA envelope or gate", "LFO rate"],
                 ["LFO", "LFO PW", "LFO CUT", "LFO PIT", "KEYTRK 0, 50, 100 %"]],
                ["<b>Gate modes.</b> REST: the stage is silent for all its pulses. SINGLE: one note on the first "
                 "pulse. MULTI: a note on every pulse. HOLD: one note held through all the pulses.",
                 "<b>MODE.</b> FWD 1 to LAST. REV backwards. PEND there and back. RANDOM any stage. DRUNK mostly "
                 "forward, sometimes staying or stepping back.",
                 "<b>Keys.</b> On the STAGE pages the first eight white keys pick the stage to edit. On every "
                 "other page the keys transpose. <b>SEQ</b> rolls a whole new pattern using the GEN page; it "
                 "replaces all eight stages, which you can then edit. Presets keep the stages. With EDIT (KEYS, section 4) the keys play it instead."]))
    add(note("<b>Reading the picture.</b> The pattern as a star: each stage is a point around the middle, as far out "
             "as its pitch is high, joined in playing order (a thick line: SLIDE). White: an accent or the stage playing "
             "(it glows, with a ray to the middle). Its pulses are beads inside the point: cyan where a note starts, "
             "hollow for REST. Dark: skipped or beyond LAST. An amber ring marks the stage being edited.", PAPER_LIME))
    add(Spacer(1, 8))

    add(machine("Perc Box", "perc", PLAY + ["t3", "b13", "e0:-5", "b13"] + ["r3.3"],
                "Hat, clap and a metallic FM perc in one track. Each has its own Euclidean pattern: HITS are spread "
                "as evenly as 16 steps allow, and ROTATE turns the pattern round the bar.",
                [["HAT", "HITS 0 to 16", "ROTATE 0 to 15", "DECAY", "OPEN how long the off-beat hats ring"],
                 ["CLAP", "HITS", "ROTATE", "DECAY tail", "TONE"],
                 ["PERC", "HITS", "ROTATE", "PITCH semitones", "DECAY"],
                 ["SHAPE", "HAT TON brightness", "FM amount", "RATIO 1.41, 2.00, 2.76, 3.50", "ACCENT how much the "
                  "strong steps stand out"],
                 ["LEVELS", "HAT", "CLAP", "PERC", "-"]],
                ["<b>Keys:</b> the step editor, on every page. The sixteen white keys, F3 to G5, are the sixteen steps and switch the chosen voice there; the first three black keys choose HAT, CLAP or PERC, the fourth CLEARs that voice. The keys light the voice's steps and the step playing blinks through them. Turning HITS or ROTATE writes that voice's Euclidean pattern again, over its edits. Presets keep the steps.",
                 "<b>Picture:</b> three rings of 16 steps, HAT outside (cyan), CLAP (violet), PERC inside (amber); a hand sweeps round with the bar and each hit flashes white. The ring the keys edit is drawn brighter.",
                 "Useful starts: hat 4 hits rotated 2 is the off-beat; 16 hits is straight sixteenths. Clap 2 hits "
                 "rotated 4 falls on beats 2 and 4. SEQ and the keys do nothing here."]))

    add(machine("Phrase Box", "phrase", PLAY + ["t3", "b13", "e0:-4", "b13"] + ["k4", "r6.3"],
                "An FX box. It counts phrases and plays a transition at every phrase line (a build before it, a hit "
                "on it, a fall after it), and between the lines it drops cinematic shots on the off-beats: metal, "
                "whoosh, braam, glitch, drop. Every shot is also a pad on the keys. Everything rings in a room of "
                "its own (TAIL) and through a saturator, like sample-pack FX. Everything pitched sits on G.",
                [["PHRASE", "PHRASE length in steps: 16, 32, 64, 128, 256", "FX which transition", "LEAD how many "
                  "steps the build and the fall take: 4 to 64", "RNDLEN with VARY: also vary the lead"],
                 ["RISE", "RESO of the sweep", "TONE noise to saws", "PITCH semitones, the shots too",
                  "TAIL of the hit, the metal and the room"],
                 ["HIT", "CRASH noise in the hit", "DRIVE", "CRUSH fewer bits and a lower rate, on everything", "-"],
                 ["SHOTS", "DENSITY the chance of a shot in a bar (0: none)", "EVERY 1, 2 or 4 bars",
                  "COLOR low-pass on the shots", "SHOTS their level"]],
                ["<b>FX:</b> HIT, RISE, R+HIT, ROLL (snare roll), DOWN (downlifter), SWELL (reverse cymbal), SIREN, "
                 "KICKS (kick roll), ZAP, SUB (sub drop), JET (a flanged whoosh into a metal hit), METAL (a riser "
                 "into a metal hit), ALL, or VARY, which picks a new combination every phrase.",
                 "<b>Keys:</b> eight pads, then the same an octave up: HIT (an impact: sub, body, crack, crash), ZAP "
                 "(a dub laser over a sub), METAL (a struck plate), WHOOSH (a pass-by), BRAAM (a distorted brass "
                 "stack), GLITCH (cut-up noise and bleeps), JET (a two-beat flanged whoosh), DROP (a downlifter and a "
                 "falling sub). The playing pad lights. DENSITY draws its shots from Metal, Whoosh, Glitch, Drop, Zap "
                 "and Braam, never over a build or on the line. <b>SEQ:</b> a random shot now.",
                 "<b>Picture:</b> a radar: the sweep goes round once per phrase, its lead shaded (amber once it is in it); "
                 "a shot bursts as a ring, the boom swells the middle. The next transition is written at the top, the "
                 "step of the phrase large at the right, the last shot under it."]))

    add(machine("Sismo Box", "sismo", PLAY + ["t1", "r3.3"],
                "Kick and rumble, after the Sismo plugin. A synthesized kick on every beat, and under it a low "
                "burst on every sixteenth, shaped by a groove, filtered, saturated and ducked by the kick.",
                [["RUMBLE", "RUMBLE level", "GROOVE Roll, Offbeat, Gallop, Triplet, Warehouse, or GEN (generated)",
                  "WEIGHT how dark or open", "GRIT saturation"],
                 ["KICK", "PUMP how hard the kick ducks the rumble", "PITCH semitones", "DECAY of the kick",
                  "TAIL of the rumble"],
                 ["PUNCH", "CLICK attack", "SNAP depth of the pitch drop", "SEED which generated groove", "-"]],
                ["<b>Picture:</b> the groove as sixteen spokes round a core, each as long as its rumble is strong (the kicks as dots inside); the step playing lights up, each kick swells the core and sends a ring out, and a seismograph line shakes with the rumble.",
                 "<b>SEQ:</b> switches GROOVE to GEN and rolls the next one.",
                 "<b>Keys:</b> the step editor, on every page. The sixteen white keys, F3 to G5, are the steps; the first black key chooses KICK, the second RUMBLE, the third CLEARs the chosen one. A white key switches the kick on that step, or the rumble burst (strong, or a hole). The keys light the steps, the step playing blinks through. GROOVE and SEED write the rumble again when they change; the kicks stay. Presets keep the steps."]))

    add(machine("Prisma", "prisma", PLAY + ["t3", "b13", "e0:-3", "b13"] + ["r3.3"],
                "A macro oscillator: one voice, eight ways to make it, all played with the same three knobs, and a "
                "low-pass gate after it that each note opens and that closes by itself. It plays its own generative "
                "line. Not on a track at switch-on; load it with REC (the MACHINE menu).",
                [["MODEL", "MODEL", "HARM", "TIMBRE", "MORPH"],
                 ["NOTES", "SEED", "HITS", "LENGTH 3 to 16", "SCALE"],
                 ["GATE", "DECAY how fast the gate closes", "COLOR a VCA (left) to a filter (right)",
                  "RANGE 1 to 3 octaves", "GLIDE"],
                 ["MOVE", "MOVE sweeps TIMBRE", "RATE one sweep every 1 to 16 bars", "EVOLVE how often the line changes",
                  "TMOD each note pushes TIMBRE (negative pulls)"]],
                ["<b>Models</b> (HARM, TIMBRE, MORPH): VA two saws (detune, saw to square, second saw); FOLD a "
                 "folded sine (bend, fold, sub octave); FM two operators (ratio, index, feedback); VOWEL a buzz "
                 "through two formants (shift, A-E-I-O-U, narrow); PARTIAL eight harmonics (where, odd against even, "
                 "how wide); STRING plucked (brightness, ring, pluck to bow); MODAL struck (inharmonic, mallet, "
                 "ring); DUST crackles through a resonance (how many, how high, how resonant).",
                 "<b>Picture:</b> the sound wrapped round a circle (a polar scope), glowing while the gate is open, the model's name "
                 "inside; the line around it as sixteen points, as far out as their note. <b>SEQ:</b> a new seed. "
                 "<b>Keys:</b> move the root. With EDIT (KEYS, section 4) the keys play it instead."]))

    add(machine("Pulsar", "pulsar", PLAY + ["t3", "b13", "e0:-2", "b13"] + ["r6.3"],
                "A dark machine voice that talks in loops. A saw hard-synced to the note runs through two formant "
                "band-passes, so it sounds like a machine speaking; on every hit the sync leaps up and falls back (a zap). "
                "Two fixed lanes of other lengths than the bar turn against the sixteen steps: lane A moves the sync, "
                "lane B the vowel. A 5 against a 7 against 16 only comes round every 560 steps, so the line keeps "
                "turning without anything random. Not on a track at switch-on; load it with REC.",
                [["PULSAR", "SYNC how far above the note the synced saw runs", "ZAP how far the sync leaps on a hit",
                  "VOWEL a dark oo to an open ae", "DECAY how long a hit lasts (50 to 800 ms)"],
                 ["LANES", "LEN A lane A's length, 2 to 15 steps (it moves the sync)", "LEN B lane B's length (it moves the vowel)",
                  "DEPTH how far the lanes move", "NOISE a grain of air on each hit"],
                 ["LINE", "SEED which line and which lanes", "SPREAD how often a hit leaves the root for a neighbour",
                  "DENSITY how many of the sixteen steps hit (4 to 16)", "ACCENT how much the accents stand out"]],
                ["<b>SEQ:</b> the next seed. <b>Keys:</b> transpose (the G in the middle plays it as written, G2); "
                 "with EDIT (KEYS, section 4) the keys play it while the lanes keep turning. It follows Swarm Engine's chord.",
                 "<b>Picture:</b> a pulsar: a core that flares with each hit, two beams sweeping round it, one per lane, "
                 "each lane a ring of dots with its step lit; the line on the outer ring, a tick per hit sized by its accent."]))

    add(machine("Stab Box", "stab", PLAY + ["t3", "b13", "e0:-1", "b13"] + ["r3.3"],
                "Dub techno chord stabs: four saws on a chord, a resonant filter that pings open on each stab. "
                "Not on a track at switch-on; load it with REC (the MACHINE menu). It wants the delay: turn up DELAY on its MIX page.",
                [["CHORD", "CHORD Min, Min7, Min9, Dub, Sus4, 5th, Min11", "RHYTHM Off, Dub, Push, 3/16, One, Man "
                  "(only SEQ)", "PROG chord per bar: Stay, i-VI, i-iv, i-VII, Fall", "ROOT semitones"],
                 ["FILTER", "CUTOFF", "ENV how far the stab opens it", "DECAY", "RESO"],
                 ["VOICE", "DETUNE", "-", "-", "-"]],
                ["<b>Picture:</b> the chord as four beams of light where its notes are, burning white on each stab; the progression's bars at the top, the sixteen steps at the bottom.",
                 "<b>SEQ:</b> a stab now. <b>Keys:</b> the step editor, on every page: the sixteen white keys switch a stab on each step, the first black key CLEARs them; lit steps, the step playing blinks through. RHYTHM writes its figure again when turned. Presets keep the steps. With EDIT (KEYS, section 4) the keys play it instead. A key plays the chord on its note."]))

    add(machine("Swarm Engine", "swarm", PLAY + ["t4", "r6.3"],
                "A chord of 16 oscillators (four voices, each a centre oscillator and three detuned ones) that never "
                "stands still. The voices breathe on their own cycles, 3, 5, 7 and 11 beats long, so the balance of "
                "the chord keeps turning; the detune wanders every bar; the chord travels along a path and glides "
                "there; a sixteen-step pulse opens the level and the filter. Everything is counted in beats, so it "
                "moves in time with the track.",
                [["SWARM", "TUNE semitones (G at switch-on)", "SPREAD detune", "CHORD Root, 5th, Min7, Sus, Min9, Cluster",
                  "WAVE saw, pulse, fold, XOR"],
                 ["MOVE", "DRIFT how much the voices breathe and wander, and the pulse bends", "CHANGE the chord moves "
                  "every 1, 2, 4 or 8 bars, or OFF", "PATH Minor (i iv i v), Dorian (i ii i v), Pedal, Wide",
                  "GLIDE how slowly the swarm moves to the next chord"],
                 ["PULSE", "PULSE 0 a pure drone, 100 only the hits", "HITS in the bar, spread evenly",
                  "DECAY of each hit", "SEED turns the pattern (SEQ: the next)"],
                 ["TONE", "TONE low-pass", "RESO", "MOVE sweep of TONE over eight bars", "FOLD (for WAVE fold)"]],
                ["<b>Keys:</b> the pulse's step editor, on every page: the sixteen white keys switch the steps, the "
                 "first black key CLEARs them; lit steps, the step playing blinks through. HITS and SEED write the "
                 "steps again only when turned. DRIFT bends the pattern a little each bar on an eight-bar cycle "
                 "(never step 1). The paths keep a minor seventh on every root inside the key, so the swarm can "
                 "travel over a kick on the root.",
                 "<b>Picture:</b> the swarm: each voice a flock of four oscillators on its own tilted orbit, breathing with "
                 "the voice and thrown out by each pulse. Underneath, the steps: green set, dark green added by "
                 "DRIFT this bar, grey dropped, white playing."]))

    add(machine("Textura", "textura", PLAY + ["t3", "r3.3"],
                "The haze around the groove, in key: noise played through four resonators tuned to a chord, so "
                "the air sings the harmony, as in dub techno. Each voice swells and fades slowly on its own, and the "
                "whole haze is pushed down on every beat and rises back, so it breathes with the kick. With Swarm Engine "
                "on a track, the haze follows the swarm's chord and glides there, so the two never clash.",
                [["TEXTURE", "CHORD Minor, Min 7, Min 9, Sus, Fifths", "TONE breathy noise to singing tones",
                  "OCTAVE the register, G2 to G5 (G4 at switch-on)", "DRIFT how far the voices swell and fade"],
                 ["MOTION", "PUMP how far each beat pushes it down", "RELEASE how slowly it comes back",
                  "AIR hiss on top", "CRACKLE dust"]],
                ["The keys move the root (G by default). SEQ rolls a new drift. It sounds while the transport runs. "
                 "<b>Picture:</b> the four voices as clouds of light drifting slowly, as big as they are loud, pushed down on each beat; dust glints with CRACKLE."]))

    add(machine("Umbra", "umbra", PLAY + ["t4", "b1", "r6.3"],
                "Dark, futuristic sound design in the way of STNDRD's own synths: grainy metallic hits over a low "
                "line that never stops. Each hit is an FM pair at an inharmonic ratio with a burst of band-passed "
                "noise, rung through a tuned comb whose length sweeps over four bars, then into a dark room of its "
                "own; the drone on the root (G2) swells and opens with every hit. On track 5 at switch-on.",
                [["UMBRA", "COLOR the FM ratio, 1 to 4: whole numbers tuned, between them metal", "METAL the FM index",
                  "NOISE the noise burst", "DECAY how long a hit rings (30 to 680 ms)"],
                 ["VOICE", "COMB the comb's feedback", "SWEEP how far the comb sweeps over four bars",
                  "SPACE the room: how much and how long", "DRONE the low line's level"],
                 ["LINE", "SEED which line", "SPREAD how often a hit leaves the root for a neighbour",
                  "DENSITY how many of the sixteen steps fire (4 to 16)", "ACCENT how much the accents stand out"]],
                ["<b>SEQ:</b> the next seed. <b>Keys:</b> transpose (the G in the middle plays it as written); "
                 "with EDIT (KEYS, section 4) the keys fire hits and move the drone. It follows Swarm Engine's chord. "
                 "A track is mono: the width comes from the master's reverb.",
                 "<b>Picture:</b> an eclipse: a dark disc whose corona flares with each hit; the line orbits outside, "
                 "a point per step sized by its accent, raised and violet when it leaves the root, a dot for a rest, the step playing white."]))
    add(PageBreak())

    # ---- 7
    add(Paragraph("7. Breaks OS", S["h1"]))
    add(p("Choose <b>BREAKS OS</b> in the power-on menu. It starts at 86 BPM (half-time drum and bass: the break plays "
          "at x2, 172) with six machines of its own, dark by default: a deep sub kick and a bright snare, a "
          "Reese wub, a pad, a rave stab, keys and FX. The panel, FILTER, MIX, Master, presets and System work as "
          "in VAVE OS; its presets and settings are its own."))
    add(machine("Breaks", "brk_breaks", PLAY + ["t1", "r3.3"],
                "A synthesized breakbeat (kick, snare, ghosts, hats, ride; no samples) on a two-bar pattern of 32 "
                "slices, cut up and re-sequenced as it plays, the way jungle and drum and bass edit theirs.",
                [["GROOVE", "STYLE Break, 2-Step, Jungle, Half", "SEED which pattern (SEQ: the next)",
                  "SPEED x1, or x2: the break at double speed over 86 BPM", "SWING"],
                 ["CHOP", "CHOP how often a slice is swapped", "STUTTER two or three hits in one",
                  "FILL more chops every fourth bar", "HUMAN loosens the velocities"],
                 ["KIT", "KICK level", "SNARE level", "HATS level", "RIDE level"],
                 ["TONE", "TUNE the kit", "DECAY", "CRUNCH drive and a lower sample rate", "BRIGHT snare and hats"],
                 ["EDIT", "INST the drum the keys edit", "BAR 1 or 2", "-", "-"]],
                ["<b>Keys:</b> the step editor, on every page. White keys F3 to G5: the sixteen steps of the bar; each "
                 "press switches the chosen drum there. Black keys from the left: KICK, SNARE, GHOST, HAT, OPEN, RIDE, "
                 "ACCENT (the loud steps), BAR 1, BAR 2, CLEAR (that drum off in the bar), COPY (the bar onto the "
                 "other). The keys light the drum's steps; the step playing blinks through. Presets keep the steps; "
                 "SEQ rolls a new pattern over them.",
                 "<b>Picture:</b> the two bars, a column of lights per slice (kick at the bottom green, snare cyan, hats violet, "
                 "accent a white cap); the slice playing glows, a chopped slice arcs back to where it was taken from; "
                 "the drum and bar the keys edit in amber."]))
    add(machine("Reese", "brk_reese", PLAY + ["t2", "r3.3"],
                "The dark drum and bass wub: two square waves a few cents apart on a low root whose fundamental is "
                "filtered out (heard by its 3rd, 5th and 7th), driven into a 24 dB low-pass that wubs in time. It "
                "plays its own half-time line, mostly the root, long notes that slide.",
                [["REESE", "DETUNE how far apart", "CUTOFF", "RESO", "DRIVE"],
                 ["MOVE", "ENV filter opening per note", "MOVE how deep the wub", "RATE 1/8 to 4 bars", "SUSTAIN the held level"],
                 ["LINE", "SEED (SEQ: the next)", "NOTES in two bars", "SLIDE how often they glide", "SCALE Minor, Phryg, Root+5"],
                 ["VOICE", "OCTAVE", "LEVEL", "-", "-"]],
                ["<b>Keys:</b> move the root (E by default). With EDIT (KEYS, section 4) the keys play it: held, the note sustains; a key pressed while another is held glides there. <b>Picture:</b> two waves a hair apart beating against each other, squeezed by the wub; the line glows along the bottom."]))
    add(machine("Atmos", "brk_atmos", PLAY + ["t3", "r3.3"],
                "The dark pad under the breaks: four detuned saws on a chord that moves down a minor progression, a "
                "breath of noise, a low filter swinging slowly. It swells in and out.",
                [["PAD", "DARK the filter", "MOVE how far it swings", "AIR noise", "DETUNE"],
                 ["CHORDS", "CHORD Minor, Min 9, Sus, Fifths", "CHANGE every 2, 4, 8 bars or Never", "ATTACK", "RELEASE"],
                 ["LEVEL", "LEVEL", "-", "-", "-"]],
                ["<b>Keys:</b> move the root. With EDIT (KEYS, section 4) a key held swells the chord on its note; let go, it fades. <b>SEQ:</b> the next chord, on the next bar. <b>Picture:</b> an aurora, a curtain of light per note of the chord, brighter as the filter swings open."]))
    add(machine("Hoover", "brk_hoover", PLAY + ["t4", "r3.3"],
                "The rave stab of jungle and hardcore: four detuned pulse-like saws that swoop down onto each note, "
                "through a low-pass and a drive, in sparse half-time stabs on a dark riff.",
                [["HOOVER", "BEND semitones it swoops from", "DETUNE", "CUTOFF", "DRIVE"],
                 ["RIFF", "SEED (SEQ: the next)", "HITS in two bars", "DECAY", "OCTAVE"],
                 ["LEVEL", "LEVEL", "-", "-", "-"]],
                ["<b>Keys:</b> move the root. With EDIT (KEYS, section 4) each key fires a stab on its note, swooping from BEND. <b>Picture:</b> a vortex of three arms flung out by each stab, the riff as a ring of points."]))
    add(machine("Keys", "brk_keys", PLAY + ["t3", "b13", "e0:2", "b13"] + ["r3.3"],
                "A dark FM electric piano: four voices with a tine that rings briefly, minor chords comping off the "
                "beat on a slow minor progression, swaying with a tremolo.",
                [["PIANO", "TONE", "TINE", "DECAY", "TREMOLO"],
                 ["COMP", "CHORD Min 7, Min 9, Min 11, Sus 4", "SEED (SEQ: the next)", "HITS in two bars", "OCTAVE"],
                 ["LEVEL", "LEVEL", "-", "-", "-"]],
                ["<b>Keys:</b> move the root. With EDIT (KEYS, section 4) a key plays the chord on its note and lets it ring. <b>Picture:</b> four tines swaying as the chord rings and settling as it dies; the comping pattern along the bottom."]))
    add(machine("FX", "brk_fx", PLAY + ["t3", "b13", "e0:1", "b13"] + ["r6.3"],
                "The sound design between the breaks: a noise riser over the last bars of every phrase that drops "
                "away on the one, a dark wind under it, and laser zaps on random off-beats.",
                [["FX", "RISE bars of riser", "PHRASE 4, 8 or 16 bars", "WIND", "ZAPS how often"],
                 ["LEVEL", "TONE", "LEVEL", "-", "-"]],
                ["<b>SEQ:</b> a riser now. <b>Picture:</b> sparks climbing, more and faster as the riser builds, the wind as streaks, a zap flashing the edges."]))
    add(PageBreak())

    add(Paragraph("8. Master", S["h1"]))
    add(Table([[[p("Press <b>ARP</b>. The Master works like a track: eleven pages, four knobs. Only the stereo mix "
                   "goes through it; the separate track outputs stay dry."),
                 table([
                     ["Page", "KNOB 1", "KNOB 2", "KNOB 3", "KNOB 4"],
                     ["DELAY", "TIME 1/16, 1/8, 3/16, 1/4, 3/8, 1/2, locked to the tempo", "FEEDBK repeats",
                      "TONE how dark the repeats get", "RETURN delay level"],
                     ["REVERB", "SIZE", "DAMP", "RETURN reverb level", "-"],
                     ["MOD", "TYPE Chorus, Flanger, Phaser", "RATE of the sweep", "DEPTH", "RETURN level of what the tracks send (MOD on MIX)"],
                     ["CORPUS", "NOTE the resonator's pitch, C to B", "DECAY from a knock to a long ring",
                      "BRIGHT how much the upper modes sing", "MIX 0 is off"],
                     ["OUTPUT", "FILTER left of centre closes a low-pass; right opens a high-pass; centre is off",
                      "DRIVE", "PUMP how far each beat ducks every track except the one holding Sismo Box", "-"],
                     ["GLUE", "AMOUNT threshold, ratio and make-up together", "RELEASE", "CHAOS lets the release wander",
                      "MIX 0 is off"],
                     ["LFO 1 to 4", "SHAPE Sine, Tri, Saw, Square, S&H, Drunk", "RATE 1/16 to 32 bars, locked to the tempo",
                      "DEPTH", "TARGET a knob of any track (T2 CUTOFF), then at the end of the list each track's FILTER (T2 F.CUTOFF, T2 F.RESO; set the track's FILTER TYPE first), or OFF; turning it lists them"],
                     ["EVOLVE", "EVOLVE the chance, each bar, that an LFO changes on its own", "SEED", "-", "-"],
                 ], [18, 27, 24, 27, 24]),
                 Spacer(1, 4),
                 p("What reaches the delay, the reverb and MOD is set per track, on its MIX page. With all sends at 0 "
                   "the effects are silent whatever RETURN says. PUMP is the sidechain of a techno mix; it acts on "
                   "the stereo mix only, so the separate track outputs are not ducked. The picture is the mix as a sun, as big and bright as "
                   "the output, with the four tracks as arcs round it in their colours and left and right at the edges; on GLUE a dark arc inside eats the sun as far as the compressor pulls down. "
                   "The order is delay and reverb, MOD, CORPUS, GLUE, FILTER, DRIVE. CORPUS rings like a struck bar: four "
                   "modes tuned to NOTE, so the mix picks up a pitch; set NOTE to the key of the song. GLUE is Axiom's "
                   "chaos compressor on the whole mix: with CHAOS up its release moves on its own, so the pumping breathes "
                   "instead of repeating. <b>LFOs:</b> a knob an LFO moves keeps its own value: it shows it, you can still "
                   "turn it, and presets keep it; the LFO swings the sound around it by DEPTH. With EVOLVE up, once a bar "
                   "one LFO may change its rate, shape, depth or (above 60) its target by itself, and you see the knobs "
                   "move. On the LFO pages the picture shows the four LFOs swinging.")],
                picture("master", *PLAY, "b10", "r3.3")]], colWidths=[122 * mm, 48 * mm],
              style=TableStyle([("VALIGN", (0, 0), (-1, -1), "TOP"), ("LEFTPADDING", (0, 0), (-1, -1), 0),
                               ("RIGHTPADDING", (0, 0), (0, 0), 8)])))

    # ---- 8
    add(Paragraph("9. Presets", S["h1"]))
    add(Table([[[table([
        ["To", "Do this"],
        ["Open", "Press SAVE. The eight slots appear; a dot marks the ones in use."],
        ["Pick a slot", "Turn SELECT."],
        ["Store", "Press SAVE again. The top line says SAVED. A slot in use is overwritten without asking."],
        ["Load", "Press OCT+. The top line says LOADED. On an empty slot it says SWITCH-ON and brings back the switch-on sound (tracks, every parameter, the mix, the tempo): save that over slot 1 to start from it at power-on."],
        ["Leave", "Press OCT-."],
    ], [24, 94]),
        Spacer(1, 4),
        p("A preset holds: the machine on each track, every parameter of those machines, level, sends and mute "
          "of each track, the Master, and the tempo. It does not hold the System settings."),
        p("Loading while playing is fine; patterns carry on from where they are."),
        p("In the emulator, presets are kept by the browser on that computer. " + DEVICE +
          "They will be kept in the FM-1's memory; that part is not written yet.")],
        picture("presets", "b9", "e0:1", "b9", "b12", "b9", "r1")]], colWidths=[122 * mm, 48 * mm],
        style=TableStyle([("VALIGN", (0, 0), (-1, -1), "TOP"), ("LEFTPADDING", (0, 0), (-1, -1), 0),
                               ("RIGHTPADDING", (0, 0), (0, 0), 8)])))
    add(PageBreak())

    # ---- 9
    add(Paragraph("10. System settings", S["h1"]))
    add(p("Press <b>ARP twice</b> (once for Master, again for System), or press OCT+ past track 4. These "
          "settings belong to the instrument, not to a preset. They are written to memory when you leave System."))
    add(Table([[captioned(picture("system1", "b10", "b10", "r0.5", size=52 * mm), "CLOCK"),
                captioned(picture("system2", "b10", "b10", "e0:1", "r0.5", size=52 * mm), "LINK"),
                captioned(picture("system3", "b10", "b10", "e0:2", "r0.5", size=52 * mm), "PANEL")]],
              colWidths=[56 * mm] * 3))
    add(Spacer(1, 6))
    add(table([
        ["Page", "Setting", "Values", "What it does"],
        ["CLOCK", "SOURCE", "AUTO, INT", "AUTO follows MIDI clock whenever it arrives and goes back to its own tempo "
                                         "one second after it stops. INT ignores outside clock. Works now."],
        ["", "OFFSET", "-40 to +40 ms", "Moves the instrument against the clock it follows. Negative plays earlier: "
                                        "use it to take out the delay of a Bluetooth link. Works now."],
        ["", "SEND", "OFF, ON", DEVICE + "Sends its own MIDI clock, Start and Stop."],
        ["LINK", "BT MIDI", "OFF, ON", DEVICE + "Switches Bluetooth MIDI on; the radio starts while stopped. "
                                       "See section 10."],
        ["", "USB OUT", "STEREO, TRACKS", DEVICE + "What the computer sees: the stereo mix, or tracks 1 to 4 as four "
                                          "mono inputs. A change makes the FM-1 reconnect to the computer. See section 11."],
        ["", "BITS", "16, 24", "No effect yet: the computer chooses 16 or 24 bits itself."],
        ["PANEL", "BRIGHT", "10 to 100", "Screen brightness. The emulator dims its screen with it."],
        ["", "KEY LED", "OFF, ON", DEVICE + "Lights in the keys."],
    ], [16, 20, 28, 106]))
    add(Spacer(1, 4))
    add(p("The picture on this screen is a status board: whether the clock is its own or followed, what the USB "
          "output is set to, and whether Bluetooth MIDI is on."))

    # ---- 10
    add(Paragraph("11. Clock and Bluetooth", S["h1"]))
    add(p("With SOURCE on AUTO, Drelva Vave follows MIDI clock from any input. The tempo display turns green and "
          "reads EXT. MIDI Start makes it play from step 1, Stop stops it, Continue carries on. Its own PLAY still "
          "works. ALGORITHM is ignored while it follows."))
    add(p("A Bluetooth clock does not arrive evenly: the link sends several ticks together every 15 to 45 ms, each "
          "with the time it was sent. Drelva Vave does not play each tick as it comes: it puts each tick back at "
          "its own time, fits a straight line through the last two beats of ticks (its slope is the tempo), runs "
          "its own steady clock on that line and corrects itself gently towards the master. Measured in the "
          "emulator at 134 BPM (<font face='Courier'>tools/clock_test.mjs</font>):"))
    add(table([
        ["Link", "Steps wander by", "Average lateness"],
        ["Even clock, ticks up to 10 ms late", "1.6 ms", "6 ms"],
        ["Even clock, ticks up to 20 ms late", "3.6 ms", "11 ms"],
        ["Bluetooth, a packet every 15, 30 or 45 ms", "under 0.1 ms", "0 ms"],
        ["Bluetooth, a packet every 90 ms", "5 ms", "7 ms"],
        ["Bunched ticks without times, every 45 ms", "2 ms", "23 ms"],
    ], [80, 44, 46]))
    add(Spacer(1, 4))
    add(p("The average lateness is about half the unevenness, and it is steady, so OFFSET removes it: for a link "
          "that is up to 20 ms late, try OFFSET -10. With a very uneven clock the first two or three beats after "
          "Start can be off by a few tens of milliseconds before it settles."))
    add(p("<b>Bluetooth:</b> stop playback, open System (ARP twice), go to the LINK page and set BT MIDI to ON. The "
          "radio starts and the Bluetooth line reads <b>VISIBLE XXXX</b>: the FM-1 now advertises as "
          "<b>Drelva XXXX</b>. Connect to it from the other side: on an OXI One, from its Bluetooth MIDI device list; "
          "on a Mac, Audio MIDI Setup; on a phone, the app's Bluetooth MIDI screen. When the link is up the line "
          "reads <b>BLE CONNECTED</b> and the light beside it turns on; with SOURCE on AUTO the clock follows. "
          "The pairing is kept across power-on. The line can also read STOP TO START (press PLAY to stop first), "
          "PAIRING CODE (enter the code on the other device), FORGET ON PEER (forget Drelva on the other device and "
          "connect again) or NO RADIO DATA (reinstall the firmware). Starting the radio briefly holds the audio, "
          "which can add one to LATE."))
    add(note(DEVICE + "The Bluetooth code is Melodee's port of the Optimist stack, unchanged; on this firmware it "
             "has run only in the emulator. The real unevenness of the link will be written here after the first "
             "test with the OXI One."))

    # ---- 11
    add(Paragraph("12. USB audio", S["h1"]))
    add(p("The FM-1 is a class-compliant USB audio device: no driver. It uses the USB audio layout of Melodee, "
          "the firmware it is built on, which has two modes (System &gt; LINK &gt; USB OUT):"))
    add(table([
        ["USB OUT", "Inputs", "Carries"],
        ["STEREO", "2", "The stereo mix with the Master effects, as the headphone output plays it."],
        ["TRACKS", "4", "Tracks 1 to 4, mono, after the track's level and mute, without delay, reverb, filter or "
                        "drive."],
    ], [22, 18, 130]))
    add(Spacer(1, 4))
    add(p("The channels follow the tracks, not the machines: if you load another machine on track 3, channel 3 "
          "carries it. The four tracks as separate inputs use the four-stem USB mode."))
    add(p("On Windows a device with more than two channels usually needs an ASIO layer for Ableton Live to see "
          "them all (ASIO4ALL or FlexASIO). How many channels Windows accepts from the FM-1 without a driver is "
          "not known yet."))

    # ---- 13
    add(Paragraph("13. The Drelva app", S["h1"]))
    add(p("The Drelva app controls the FM-1 from a computer or a phone (Windows, macOS, Android and iPhone). It asks the "
          "unit which machines, pages and parameters it has, so it always matches the firmware, and it draws the "
          "unit's own screens live: it runs the same core silently beside it and follows what the FM-1 does."))
    add(table([
        ["In the app", "What it does"],
        ["Tracks", "The six tracks with their machine, meter and mute; tap one to work on it, hold to load another machine."],
        ["Knobs", "The selected track's pages, four knobs each, with the machine's picture above them."],
        ["Mixer", "Level and sends of all six tracks, with meters."],
        ["Master", "The Master's pages, like on the unit (section 8)."],
        ["Screen", "The FM-1's whole screen, live."],
        ["Transport", "Play and stop, tempo (unless it follows an outside clock), presets."],
    ], [30, 140]))
    add(Spacer(1, 4))
    add(table([
        ["To connect", "Do this"],
        ["Computer", "The FM-1's USB cable to the computer, then open the app. Close other programs that hold its MIDI port (Ableton, for one)."],
        ["Phone", "A USB-C to USB-C cable, or an OTG adapter, from the phone to the FM-1."],
        ["Bluetooth", "SYSTEM: BT MIDI on, while stopped (section 11). The app finds the unit as <b>Drelva XXXX</b>. Meters and the "
                      "screen update less often than over USB. There is one Bluetooth link: the app and an OXI (or a computer) "
                      "cannot both be connected."],
    ], [30, 140]))
    add(Spacer(1, 4))
    add(note(DEVICE + "Control over Bluetooth needs the firmware of 27 November 2026 or later; USB works with every "
             "firmware that has the app's protocol."))

    # ---- 14
    add(Paragraph("14. Quick reference", S["h1"]))
    add(table([
        ["Printed on the FM-1", "Drelva Vave", "Printed on the FM-1", "Drelva Vave"],
        ["PLAY", "Start / stop", "KNOB 1 to 4", "Page parameters"],
        ["FX (hold)", "Delay throw", "SELECT", "Page / preset slot"],
        ["SCL (hold)", "Reverb throw", "ALGORITHM", "Tempo / EXT: nudge"],
        ["ENV (hold)", "Sweep", "PRESETS", "Track level"],
        ["LFO (hold)", "Roll", "MASTER", "Volume"],
        ["EDIT", "KEYS on / off", "OCT-", "Track back / close presets"],
        ["GLO", "Mixer", "OCT+", "Track on / load preset"],
        ["HOME + white key", "Track 1 to 6", "SAVE", "Presets / store"],
        ["HOME + black key", "Mute 1 to 6", "", ""],
        ["ARP", "Master, then System", "SEQ", "New pattern / hit; in KEYS: REC"],
        ["REC", "Machine menu", "Keys", "Transpose / gate"],
    ], [38, 47, 38, 47]))

    # ---- 15
    add(Paragraph("15. Credits and licence", S["h1"]))
    add(p("Drelva Vave is free software under the GNU General Public License, version 3. Whoever gives you the "
          "firmware must also offer you its source code."))
    add(p("Its hardware layer is built on Melodee by Kerem Kilic (Ellic Studio), itself based on Felucca by "
          "Leo Kuroshita and Hugelton Instruments. The page of the browser emulator is adapted from Melodee's, "
          "with the web emulator build by David Konsumer. The machines come from Drelva Audio's Drelvarom "
          "firmware, except three new ones: Elastico (after the elastic voice of the Parkoid plugin), Perc Box and "
          "Textura. The typeface is Michroma (SIL Open Font License)."))
    add(p("M-VAVE and FM-1 are trademarks of their owner. Drelva Vave is not made, endorsed or supported by "
          "M-VAVE. Installing other firmware on an FM-1 is at your own risk: the unit has a single firmware area, "
          "and an update that is interrupted can leave it unable to start."))

    OUT.parent.mkdir(parents=True, exist_ok=True)
    doc = ManualDoc(str(OUT), pagesize=A4, leftMargin=20 * mm, rightMargin=20 * mm, topMargin=18 * mm,
                          bottomMargin=22 * mm, title="Drelva Vave - Manual", author="Drelva Audio")
    doc.addPageTemplates(PageTemplate(id="page", frames=[Frame(20 * mm, 22 * mm, 170 * mm, 257 * mm, id="main",
                                                               leftPadding=0, rightPadding=0, topPadding=0, bottomPadding=0)],
                                      onPage=page_frame))
    doc.multiBuild(story)                        # (twice: the contents learn their page numbers)
    print(OUT)


if __name__ == "__main__":
    build()
