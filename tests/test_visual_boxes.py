#!/usr/bin/env python3
"""Where boxes and pictures of tests/fixtures/visual-boxes.html are laid out
and painted, checked from page script and from the rendered frame.

The expected values are CSS's own; Chromium agrees with each of them.
"""
from pathlib import Path
import json
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "benchmarks"))
from reference_frame import read_ppm

BLUE, WHITE, NAVY = (0, 0, 255), (255, 255, 255), (0, 0, 128)
RED, YELLOW = (255, 0, 0), (255, 255, 0)

GEOMETRY = r"""(() => {
const el = id => document.getElementById(id);
const box = id => el(id).getBoundingClientRect();
const first = id => {
    const c = box(id), i = el(id).firstElementChild.getBoundingClientRect();
    return [i.left - c.left, i.top - c.top];
};
const inset = id => {
    const b = box(id), p = el(id).parentElement.getBoundingClientRect();
    return (b.left - p.left) + ',' + (b.top - p.top);
};
const style = id => getComputedStyle(el(id));
return JSON.stringify(Object.values({
    'flex-end overflow': first('end')[0],
    'center overflow': first('mid')[0],
    'safe center overflow': first('safe')[0],
    'cross-axis center overflow': first('cross')[1],
    'column flex-end overflow': first('col')[1],
    'computed safe center': style('safe').justifyContent,
    'computed center': style('mid').justifyContent,
    'indent -9999px width': box('pulled').width,
    'indent -9999em flex item width': box('pulledflex').width,
    'indent -20px width saved': box('whole').width - box('partly').width,
    'small size': parseFloat(style('small').fontSize),
    'big size': parseFloat(style('big').fontSize),
    'sub size': parseFloat(style('sub').fontSize),
    'sup size': parseFloat(style('sup').fontSize),
    'label height': box('l1').height,
    'label top in its line': box('l1').top - box('line1').top,
    'empty positioned width': box('empty').width,
    'fitted image offset': box('fit').left - 240,
    'fitted image width': box('fit').width,
    'fitted image height': box('fit').height,
    'half image offset': box('half').left - 240,
    'half image width': box('half').width,
    'half image height': box('half').height,
    'limited block image width': box('block').width,
    'limited block image height': box('block').height,
    'capped box offset of the next item': box('aftercap').left - 300,
    'card width': box('card').width,
    'inherited display': style('inherits').display,
    'second column offset': box('second').left - box('gengrid').left,
    'centred positioned flex child': inset('statmid'),
    'positioned flex child in padding': inset('statstart'),
    'positioned child of a reversed row': inset('statreverse'),
    'positioned child of a right-to-left row': inset('statrtl'),
    'positioned child of a column': inset('statcolumn'),
    'bare pseudo-element rule':
        getComputedStyle(el('bare'), '::after').letterSpacing,
    'inherited pseudo-element box-sizing':
        getComputedStyle(el('bare'), '::after').boxSizing
}).map(v => typeof v === 'number' ? Math.round(v * 100) / 100 : v));
})()"""
# The log line of a script's result is short, so the page sends the values
# alone, in the order of these names.
MEASURED = re.findall(r"^    '([^']+)':", GEOMETRY, re.MULTILINE)

# Name to (value, tolerance), or to an exact string. The label is a 10px
# font's content area (9 + 2) and its two borders, on a 16px line's baseline.
EXPECTED = {
    "flex-end overflow": (-40, 0.5),
    "center overflow": (-20, 0.5),
    "safe center overflow": (0, 0.5),
    "cross-axis center overflow": (-10, 0.5),
    "column flex-end overflow": (-20, 0.5),
    "computed safe center": "safe center",
    "computed center": "center",
    "indent -9999px width": (0, 0),
    "indent -9999em flex item width": (0, 0),
    "indent -20px width saved": (20, 1),
    "small size": (13.33, 0.1),
    "big size": (19.2, 0.1),
    "sub size": (13.33, 0.1),
    "sup size": (13.33, 0.1),
    "label height": (13, 1),
    "label top in its line": (7, 1.5),
    "empty positioned width": (0, 0),
    "fitted image offset": (0, 0.5),
    "fitted image width": (200, 0.5),
    "fitted image height": (20, 0.5),
    "half image offset": (50, 0.5),
    "half image width": (100, 0.5),
    "half image height": (10, 0.5),
    "limited block image width": (180, 0.5),
    "limited block image height": (18, 0.5),
    "capped box offset of the next item": (30, 0.5),
    "card width": (84, 0.5),
    "inherited display": "inline-block",
    "second column offset": (44, 0.5),
    "centred positioned flex child": "16,3",
    "positioned flex child in padding": "3,3",
    "positioned child of a reversed row": "42,0",
    "positioned child of a right-to-left row": "42,0",
    "positioned child of a column": "37,7",
    "bare pseudo-element rule": "3px",
    "inherited pseudo-element box-sizing": "border-box",
}

# (x, y) of the frame to the colour painted there.
PIXELS = {
    "circle keeps its centre": (20, 20, BLUE),
    "circle cuts a corner": (2, 2, WHITE),
    "triangle keeps its base": (55, 38, BLUE),
    "triangle cuts its top corner": (52, 3, WHITE),
    "one-sided inset keeps the left": (105, 20, BLUE),
    "one-sided inset cuts the right": (130, 20, WHITE),
    "ellipse keeps its centre": (170, 20, BLUE),
    "ellipse cuts its top": (170, 5, WHITE),
    "empty circle paints nothing": (220, 20, WHITE),
    "flat polygon paints nothing": (270, 20, WHITE),
    "inset keeps its middle": (421, 11, BLUE),
    "inset cuts its edge": (415, 5, WHITE),
    "a fade to transparent keeps the colour": (350, 20, NAVY),
    "an oval keeps its side": (221, 65, BLUE),
    "an oval cuts a corner": (225, 55, WHITE),
    "an oval keeps its shoulder": (232, 56, BLUE),
    "an oval clip keeps its middle": (330, 51, BLUE),
    "an oval clip cuts a corner": (305, 55, WHITE),
    "an oval border bends inside": (386, 58, NAVY),
    "an oval border keeps its middle": (390, 65, BLUE),
    "an oval border cuts a corner": (385, 55, WHITE),
    # The logo has its own document: black, not the group's red.
    "embedded logo is painted": (10, 70, (0, 0, 0)),
    "centred generated block starts": (342, 143, BLUE),
    "centred generated block is not early": (337, 143, WHITE),
    "centred generated block ends": (418, 143, BLUE),
    "centred generated block is not late": (423, 143, WHITE),
    "end-aligned generated block starts": (402, 153, BLUE),
    "end-aligned generated block is not early": (397, 153, WHITE),
    "end-aligned generated block ends": (457, 153, BLUE),
    "half-width generated block starts": (327, 163, BLUE),
    "half-width generated block ends": (403, 163, BLUE),
    "half-width generated block is not late": (408, 163, WHITE),
    "right-to-left generated block starts": (422, 173, BLUE),
    "right-to-left generated block is not early": (417, 173, WHITE),
    "full-width generated block starts": (2, 265, BLUE),
    "full-width generated block ends": (387, 265, BLUE),
    "full-width generated block is not late": (393, 265, WHITE),
    "first gradient spelling, start": (235, 92, BLUE),
    "first gradient spelling, end": (265, 92, YELLOW),
    "border picture, corner": (302, 88, RED),
    "border picture, side": (330, 88, BLUE),
    "border picture, far corner": (357, 107, RED),
    "border picture, middle": (330, 98, WHITE),
}

# visual-flow.html, whose own script checks its layout cases.
FLOW_PIXELS = {
    "a sum of lengths insets every side": (18, 18, BLUE),
    "a sum of lengths insets the start": (13, 30, WHITE),
    "a sum of lengths insets the end": (47, 30, WHITE),
    "a circle of a sum keeps its middle": (100, 12, BLUE),
    "a circle of a sum ends at its radius": (100, 6, WHITE),
    "a turned inset keeps its top": (170, 25, BLUE),
    "a turned inset cuts its bottom": (170, 35, WHITE),
    "a turned triangle has its base on top": (215, 3, BLUE),
    "a turned triangle comes to a point": (215, 55, WHITE),
    "a turned circle moves to the right": (325, 15, BLUE),
    "a turned circle leaves the left": (290, 15, WHITE),
    "an invalid shape clips nothing": (352, 2, BLUE),
    "a wide inset starts late": (95, 80, WHITE),
    "a wide inset keeps its start": (105, 80, BLUE),
    "a wide inset keeps its end": (375, 80, BLUE),
    "a wide inset ends early": (385, 80, WHITE),
    "a star has a left leg": (15, 221, BLUE),
    "a star has a right leg": (45, 221, BLUE),
    "a star is open between its legs": (30, 225, WHITE),
    "a crossed outline shows its arms": (100, 180, BLUE),
    "evenodd leaves its middle out": (100, 200, WHITE),
    "a chevron is notched": (143, 200, WHITE),
    "a chevron keeps its point": (196, 200, BLUE),
    "a turned star has its legs on the left": (219, 185, BLUE),
    "a turned star is open between them": (215, 200, WHITE),
    "an outline past the box fills its corner": (282, 172, BLUE),
    "an outline past the box cuts its side": (285, 225, WHITE),
    "an outline past the box reaches its end": (310, 228, BLUE),
    "a link's block has no background": (180, 106, WHITE),
    "generated text shares its margins": (100, 135, BLUE),
    "generated text starts late": (70, 135, WHITE),
    "generated text ends early": (130, 135, WHITE),
    "widest generated text shares its margins": (100, 150, BLUE),
    "widest generated text ends early": (130, 150, WHITE),
    "a picture without an <svg> element is not drawn": (260, 120, WHITE),
}

# The same boxes with the page at half scale: clips scale with it.
HALF_SCALE_PIXELS = {
    "ellipse keeps its centre": (85, 10, BLUE),
    "ellipse keeps its height": (85, 7, BLUE),
    "ellipse cuts its top": (85, 2, WHITE),
    "inset keeps its corner": (212, 7, BLUE),
    "inset cuts its edge": (207, 2, WHITE),
    "one-sided inset cuts the right": (65, 10, WHITE),
}


def pixel_reader(frame):
    width, height, pixels = read_ppm(frame)
    assert (width, height) == (480, 272)

    def pixel(x, y):
        at = (y * width + x) * 3
        return tuple(pixels[at:at + 3])
    return pixel


def close(a, b, tolerance=40):
    return all(abs(i - j) <= tolerance for i, j in zip(a, b))


def render(lab, output, extra=(), script=None, page="visual-boxes.html"):
    output.mkdir(parents=True, exist_ok=True)
    frame = output / "frame.ppm"
    frame.unlink(missing_ok=True)
    commands = output / "commands"
    commands.write_text(
        "pump 30 33\nidle 100\n"
        + ("" if script is None else "js " + script.replace("\n", " ") + "\n")
        + f"render {frame}\nquit\n")
    run = subprocess.run(
        [str(lab), "--fixture", str(ROOT / "tests/fixtures" / page),
         "--commands", str(commands), "--no-loop-capture",
         "--output", str(output / "last.ppm"), *extra],
        capture_output=True, text=True, errors="replace", timeout=40)
    log = run.stdout + run.stderr
    (output / "log").write_text(log)
    if not frame.exists():
        raise AssertionError("the page did not run:\n" + log[-2000:])
    return log, pixel_reader(frame)


def main():
    lab, output = (Path(arg).resolve() for arg in sys.argv[1:])
    log, pixel = render(lab, output, script=GEOMETRY)
    line = next((line for line in log.splitlines()
                 if line.startswith("loop-js ok=yes value=")), None)
    if line is None:
        raise AssertionError("the page script failed:\n" + log[-2000:])
    sent, _ = json.JSONDecoder().raw_decode(line[line.index("["):])
    if len(sent) != len(MEASURED):
        raise AssertionError(f"{len(sent)} values for {len(MEASURED)} names")
    values = dict(zip(MEASURED, sent))

    failures = []
    for name, expected in EXPECTED.items():
        value = values[name]
        if (value != expected if isinstance(expected, str)
                else abs(value - expected[0]) > expected[1]):
            failures.append(f"{name}: {value}, expected {expected}")

    for name, (x, y, colour) in PIXELS.items():
        if not close(pixel(x, y), colour, 24):
            failures.append(f"{name}: {pixel(x, y)} at {x},{y}")

    _, half = render(lab, output / "half", extra=("--page-zoom", "50"))
    for name, (x, y, colour) in HALF_SCALE_PIXELS.items():
        if not close(half(x, y), colour, 24):
            failures.append(f"half scale, {name}: {half(x, y)} at {x},{y}")

    # textLength spreads the letters over 50..190 around the anchor.
    red = [x for x in range(200) for y in range(50, 90)
           if close(pixel(x, y), RED, 90)]
    if not red or abs(min(red) - 51) > 4 or abs(max(red) - 188) > 4:
        failures.append("SVG text spans "
                        + (f"{min(red)}..{max(red)}" if red else "nothing"))

    # Each label's fill holds its text: no dark ink above or below it.
    for name, top in (("baseline", 160), ("middle", 190)):
        fill = [(x, y) for x in range(20, 70) for y in range(top - 4, top + 28)
                if close(pixel(x, y), YELLOW, 24)]
        if not fill:
            failures.append(f"{name} label has no background")
            continue
        left, right = (f(x for x, _ in fill) for f in (min, max))
        upper, lower = (f(y for _, y in fill) for f in (min, max))
        if lower - upper + 1 > 13:
            failures.append(f"{name} label is {lower - upper + 1}px tall")
        ink = [y for y in range(top - 4, top + 28)
               for x in range(left + 3, right - 2)
               if max(pixel(x, y)) < 110]
        if not ink or min(ink) <= upper - 1 or max(ink) >= lower + 1:
            failures.append(f"{name} label's text leaves its box")
    for name, top, filled in (("before", 220, True), ("inside", 232, False),
                              ("after", 244, True)):
        yellow = any(close(pixel(x, y), YELLOW, 24)
                     for x in range(40) for y in range(top + 3, top + 9))
        if yellow != filled:
            failures.append(f"the link's background {name} its block: {yellow}")

    log, flow = render(lab, output / "flow", script="flowFailures()",
                       page="visual-flow.html")
    line = next((line for line in log.splitlines()
                 if line.startswith("loop-js ")), "no script result")
    if not re.search(r'ok=yes value="[1-9]\d* cases; "', line):
        failures.append("layout cases: " + line)
    for name, (x, y, colour) in FLOW_PIXELS.items():
        if not close(flow(x, y), colour, 24):
            failures.append(f"{name}: {flow(x, y)} at {x},{y}")
    # The link's text after its block, against the right edge.
    if not any(close(flow(x, y), YELLOW, 24)
               for x in range(170, 200) for y in range(113, 123)):
        failures.append("a link's text after its block has no background")
    # The letters around a <tspan> of spaces, which collapse to one.
    letters = [[x for x in range(300, 380) if close(flow(x, 120), colour, 40)]
               for colour in (RED, BLUE)]
    if not all(letters) or not 13 <= min(letters[1]) - min(letters[0]) <= 24:
        failures.append(f"SVG letters around a space: {letters}")
    if failures:
        raise AssertionError("\n".join(failures))
    print("visual boxes passed")


if __name__ == "__main__":
    main()
