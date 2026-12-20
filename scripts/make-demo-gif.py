#!/usr/bin/env python3
"""Render the README terminal animation (assets/hb-demo.gif) with Pillow."""

from pathlib import Path
import shutil
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "assets" / "hb-demo.gif"

W, H = 1000, 470
FONT_SIZE = 13
LINE_H = 21
PAD_X = 26
TITLE_H = 34

BG = "#090d18"
CARD = "#0b1020"
TITLE_BG = "#0e1526"
BORDER = "#2b3b5c"
FG = "#c6d0ec"
BOLD_FG = "#c8d3f5"
DIM = "#66769b"
MUTED = "#6f80a6"
SEP = "#33425f"
STAR = "#e0af68"
SKY = "#7aa2f7"
GREEN = "#9ece6a"
RED = "#f7768e"
PURPLE = "#bb9af7"
CYAN = "#7dcfff"
ORANGE = "#ff9e64"
GOOSE = "#e0af68"

FONT = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", FONT_SIZE)
FONT_BOLD = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", FONT_SIZE)
FONT_SMALL = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 11)

HARNESS_COLORS = {
    "opencode": SKY,
    "pi": PURPLE,
    "claude": ORANGE,
    "codex": GREEN,
    "grok": CYAN,
    "goose": GOOSE,
}

lines = []  # each line: list of (text, color, bold)
frames = []  # (PIL.Image, duration_ms)
base = None


def seg(text, color=FG, bold=False):
    return (text, color, bold)


def bar_line(harnesses, dirty=3, ahead=2, behind=1, width=112):
    out = [
        seg("~/", DIM),
        seg("p", STAR),
        seg("/", SEP),
        seg("barness", BOLD_FG, True),
        seg(" | ", SEP),
        seg("feat/status-bar", SKY),
        seg(" | ", SEP),
        seg("●", STAR),
        seg(f" {dirty}", STAR),
        seg(" ", FG),
        seg(f"↑{ahead}", CYAN),
        seg(" ", FG),
        seg(f"↓{behind}", RED),
    ]
    for name, sessions in harnesses:
        out += [seg(" | ", SEP), seg(name, HARNESS_COLORS.get(name, FG), True)]
        for sid, active, role in sessions:
            out.append(seg(" / ", SEP))
            if active:
                out += [seg("●", STAR), seg(f" {sid}", BOLD_FG)]
                if role:
                    out.append(seg(f".{role}", MUTED))
            else:
                out += [seg("✓", GREEN), seg(f" {sid}", MUTED)]
    out.append(seg("   hb -h", DIM))
    return out


def draw_segments(draw, x, y, segments):
    for text, color, bold in segments:
        font = FONT_BOLD if bold else FONT
        draw.text((x, y), text, font=font, fill=color, anchor="la")
        x += draw.textlength(text, font=font)
    return x


def render(show_cursor=False, cursor_on=True, prompt_input=None):
    img = Image.new("RGB", (W, H), CARD)
    draw = ImageDraw.Draw(img)

    # Terminal window
    draw.rounded_rectangle((8, 8, W - 8, H - 8), radius=16, fill=BG, outline=BORDER, width=1)
    draw.rounded_rectangle((8, 8, W - 8, TITLE_H + 8), radius=16, fill=TITLE_BG)
    draw.rectangle((8, TITLE_H, W - 8, TITLE_H + 10), fill=TITLE_BG)
    draw.line((8, TITLE_H + 8, W - 8, TITLE_H + 8), fill="#1c2940", width=1)
    for i, c in enumerate((RED, STAR, GREEN)):
        draw.ellipse((22 + i * 17, 17, 31 + i * 17, 26), fill=c)
    title = "~/p/barness — hb"
    tw = draw.textlength(title, font=FONT_SMALL)
    draw.text(((W - tw) / 2, 13), title, font=FONT_SMALL, fill=DIM)

    visible = lines[-18:]
    y = TITLE_H + 22
    for line in visible:
        draw_segments(draw, PAD_X, y, line)
        y += LINE_H

    if prompt_input is not None:
        x = draw_segments(draw, PAD_X, y, [seg("$ ", STAR, True), seg(prompt_input, FG)])
        if cursor_on:
            draw.rectangle((x + 1, y + 1, x + 8, y + FONT_SIZE + 3), fill=STAR)
    elif show_cursor and cursor_on:
        draw.rectangle((PAD_X + 1, y + 1, PAD_X + 8, y + FONT_SIZE + 3), fill=STAR)
    return img


def capture(delay_ms, show_cursor=False, cursor_on=True, prompt_input=None):
    frames.append((render(show_cursor, cursor_on, prompt_input), delay_ms))


def type_command(cmd):
    # Prompt with typed characters, two chars per frame.
    step = 2
    for i in range(0, len(cmd), step):
        capture(55, prompt_input=cmd[: i + step], cursor_on=True)
    capture(260, prompt_input=cmd, cursor_on=True)
    lines.append([seg("$ ", STAR, True), seg(cmd, FG)])
    capture(120, show_cursor=True, cursor_on=True)


def output(segments, pause=0):
    lines.append(segments)
    capture(pause if pause else 650, show_cursor=True, cursor_on=True)


def add_output_with_check(text_before, highlights=(), pause=700):
    out = [seg("✓ ", GREEN, True), seg(text_before, FG)]
    for marker, color in highlights:
        out += [seg(marker, color)]
    output(out, pause)


def main():
    # Scene 1: the bar itself.
    type_command("hb")
    output(bar_line([("claude", [("c1", False, "")])]), 1400)

    # Scene 2: start two configured sessions.
    type_command("hb oc-ds41")
    output(
        [
            seg("✓ ", GREEN, True),
            seg("started ", FG),
            seg("opencode", SKY, True),
            seg(" o1", BOLD_FG),
            seg(" · planner=", DIM),
            seg("opencode-go/deepseek-v4.1-flash", FG),
            seg(" · builder=", DIM),
            seg("opencode-go/deepseek-v4.1-flash", FG),
        ],
        220,
    )
    output([seg("  · herdr hb-opencode-o1 (t7)", DIM)], 900)

    type_command("hb pi-local")
    output(
        [
            seg("✓ ", GREEN, True),
            seg("started ", FG),
            seg("pi", PURPLE, True),
            seg(" p1", BOLD_FG),
            seg(" · planner=", DIM),
            seg("flash/qwen3.8-flash-next", FG),
            seg(" · builder=", DIM),
            seg("qwen4/qwen4-35b-a3b", FG),
            seg(" · herdr hb-pi-p1 (t8)", DIM),
        ],
        900,
    )

    type_command("hb goose-local")
    output(
        [
            seg("✓ ", GREEN, True),
            seg("started ", FG),
            seg("goose", GOOSE, True),
            seg(" gs1", BOLD_FG),
            seg(" · builder=", DIM),
            seg("qwen4/qwen4-35b-a3b", FG),
            seg(" · herdr hb-goose-gs1 (t9)", DIM),
        ],
        900,
    )

    type_command("hb")
    output(
        bar_line(
            [
                ("opencode", [("o1", True, "p")]),
                ("pi", [("p1", True, "p")]),
                ("claude", [("c1", False, "")]),
                ("goose", [("gs1", True, "p")]),
            ]
        ),
        1300,
    )

    # Scene 3: hand off a file and a message to the planner.
    type_command("hb o1.p file dev/spec.md")
    output(
        [
            seg("✓ ", GREEN, True),
            seg("sent → ", FG),
            seg("opencode", SKY, True),
            seg(" o1.p", BOLD_FG),
            seg(" · dev/spec.md", FG),
        ],
        1100,
    )

    type_command('hb o1.p msg "check the narrow bar layout"')
    output(
        [
            seg("✓ ", GREEN, True),
            seg("delivered → ", FG),
            seg("opencode", SKY, True),
            seg(" o1.p", BOLD_FG),
            seg(' · "check the narrow bar layout"', FG),
        ],
        1200,
    )

    type_command('hb gs1.p msg "summarize the registry changes"')
    output(
        [
            seg("✓ ", GREEN, True),
            seg("delivered → ", FG),
            seg("goose", GOOSE, True),
            seg(" gs1.p", BOLD_FG),
            seg(' · "summarize the registry changes"', FG),
        ],
        1200,
    )

    # Scene 4: list and quit.
    type_command("hb list")
    output(
        [
            seg("HARNESS   SESSION  ROLE  STATUS  LABEL        MODELS", DIM, True)
        ],
        260,
    )
    output(
        [
            seg("opencode  ", HARNESS_COLORS["opencode"], True),
            seg("o1       p     ", FG),
            seg("active  ", STAR),
            seg("ds 41 flash  ", FG),
            seg("p=opencode-go/deepseek-v4.1-flash b=opencode-go/deepseek-v4.1-flash", DIM),
        ],
        260,
    )
    output(
        [
            seg("pi        ", HARNESS_COLORS["pi"], True),
            seg("p1       p     ", FG),
            seg("active  ", STAR),
            seg("pi-local     ", FG),
            seg("p=flash/qwen3.8-flash-next b=qwen4/qwen4-35b-a3b", DIM),
        ],
        260,
    )
    output(
        [
            seg("claude    ", HARNESS_COLORS["claude"], True),
            seg("c1       p     ", FG),
            seg("done    ", GREEN),
            seg("researcher", FG),
        ],
        260,
    )
    output(
        [
            seg("goose     ", HARNESS_COLORS["goose"], True),
            seg("gs1      p     ", FG),
            seg("active  ", STAR),
            seg("goose-local  ", FG),
            seg("b=qwen4/qwen4-35b-a3b", DIM),
        ],
        1000,
    )

    type_command("hb quit p1")
    output(
        [
            seg("✓ ", GREEN, True),
            seg("quit ", FG),
            seg("pi", PURPLE, True),
            seg(" p1", BOLD_FG),
            seg(" · pi-local", DIM),
        ],
        900,
    )

    type_command("hb")
    output(
        bar_line(
            [
                ("opencode", [("o1", True, "p")]),
                ("pi", [("p1", False, "")]),
                ("claude", [("c1", False, "")]),
                ("goose", [("gs1", True, "p")]),
            ]
        ),
        1800,
    )

    # Idle blink at the end before looping.
    for on in (False, True, False, True, False):
        capture(360, show_cursor=True, cursor_on=on)

    OUT.parent.mkdir(parents=True, exist_ok=True)
    raw = OUT.with_name(OUT.stem + ".raw.gif")
    imgs = [f[0] for f in frames]
    durations = [f[1] for f in frames]
    imgs[0].save(
        raw,
        save_all=True,
        append_images=imgs[1:],
        duration=durations,
        loop=0,
        optimize=True,
        disposal=2,
    )
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg:
        subprocess.run(
            [
                ffmpeg,
                "-y",
                "-loglevel",
                "error",
                "-i",
                str(raw),
                "-vsync",
                "0",
                "-vf",
                "split[s0][s1];[s0]palettegen=max_colors=128:stats_mode=diff[p];"
                "[s1][p]paletteuse=dither=none:diff_mode=rectangle",
                str(OUT),
            ],
            check=True,
        )
        raw.unlink()
    else:
        raw.replace(OUT)
    print(f"wrote {OUT} ({len(frames)} frames, {OUT.stat().st_size // 1024} KiB)")


if __name__ == "__main__":
    main()
