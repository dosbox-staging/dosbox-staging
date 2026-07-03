# Deinterlacer golden-image test fixtures

Reference images for the golden tests in `tests/deinterlacer_tests.cpp`
(the `DeinterlacerGoldenTest` suite). Each test loads an input frame
from `inputs/`, runs it through the FMV deinterlacer, and compares the
result against the matching file in `expected/`.


## Input frames

The inputs are synthetic frames that mimic the two fake-interlacing schemes
the deinterlacer handles.

`line-640x480.png` is for line deinterlacing (640x480 FMV titles):

- Three windows with alternating content/black scanlines, set into a solid
  border with a different gradient. The deinterlacer must find these
  interlaced areas and leave the border alone. The windows have
  irregular outlines (wavy, ellipse, and triangle). A few pixels in their
  sharpest corners are not filled in; that's expected.

- Hairline text on black below the border. All strokes are 1 pixel wide, and
  the corner pixels are missing where strokes meet at 90 degrees. The text
  must come out unchanged.

The dot frames are for dot deinterlacing (**KGB** and **Dune**, mode 13h).
These have no windows because the dot deinterlacer only handles full-width
video. The hairline text below the video must come out unchanged here, too.

- `dot-320x200.png` — the plain dot pattern

- `dot-320x400.png` — the same frame with baked-in double scanning
  (every row doubled), the real shape of a mode 13h capture

- `dot-640x400.png` — width- and height-doubled variant

When changing the inputs, keep these constraints: widths must be a multiple of
64 (the deinterlacer processes rows in 64-pixel bit-buffer chunks), the line
frame's video mode must be at least 400 lines tall with 256+ colours, and the
dot frames must be BIOS mode 13h shaped (the doubled variants' pixel
dimensions must be exact integer multiples of 320x200). Then regenerate the
references (below) and inspect them.


## Regenerating references

After an intentional behaviour change or an input-frame swap:

1. Delete the affected `.png` files in `expected/`.

2. Run the tests with:

   `ctest --preset=<preset> -R DeinterlacerGoldenTest`

3. The test harness writes the new candidates to `expected/` and fails —
   that's expected.

4. **Inspect the candidates visually.** They're committed-as-output and CI
   compares against them; a wrong reference passes forever.

5. `git add` the new references and commit.

On a mismatch the produced image is written next to the reference as
`<name>.png-ACTUAL.png` (gitignored) for side-by-side inspection.


## Tolerance

The deinterlacer is deterministic integer math, so references are compared
exactly (zero tolerance).
