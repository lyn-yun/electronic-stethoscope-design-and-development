# PCB enclosure for SketchUp

`pcb_enclosure_sketchup.rb` creates two actual 3D-print solids: one bottom
tray and one top lid. It does not use visible blocks to assemble the walls.

The bottom tray stays open while the PCBs are installed. Place the large PCB
flat on the tray floor, connect and place the small PCB, then press the lid over
the outside of the tray. The Type-C connector exits through the opening on the
short side of the large PCB and is positioned 0.8 mm outside the enclosure
face, so a cable can be inserted without reaching into the box.

## Current dimensions

- Main PCB: 38 x 21 x 1.6 mm
- Enclosure outside: 50 x 33 x 24 mm
- PCB guide clearance: 0.4 mm at the two side guides and rear guide
- Side/rear wall and floor: 2.4 mm / 2 mm; Type-C face: 1.2 mm
- Type-C opening: 11.2 x 5.4 mm, with R1.2 mm rounded corners
- Type-C opening lower edge: 2.8 mm above the enclosure bottom
- Type-C position: its center is 8.08 mm from the model's Y-min/right edge,
  placing it toward the physical right (8.75 mm from the physical left edge;
  3.91 mm from the physical right edge)

## PCB fixing

The board has no confirmed mounting holes, so the tray uses two 0.8 mm-thick
side guides and one rear guide. They are 1.2 mm high and leave 0.6 mm clearance
around the board, allowing it to drop in from the top while preventing sideways
movement. Apply one 10 x 15 mm piece of thin VHB double-sided tape to the floor
under an unpopulated area of the large PCB before closing the lid. This prevents
lift-off without pressing on components or the stacked small PCB.

## Print allowances

- Lid to tray: 0.6 mm per side, or 1.2 mm total. This is a loose but stable
  FDM slip fit and allows for normal printer error and elephant foot.
- PCB guides: 0.6 mm clearance. This prevents the board from binding during
  top-down installation.
- Type-C: the 11.2 x 5.4 mm rounded opening already provides about 1.4 mm
  clearance around the measured 8.34 x 2.56 mm connector.
- Small PCB height: the lid roof underside is 22 mm above the enclosure
  bottom, leaving 18.4 mm above the top of the 1.6 mm main PCB. Measure the
  stacked small board before printing; retain at least 2 mm below the lid.

Before printing, measure and update the constants at the top of the Ruby file:

- `SMALL_PCB_X`, `SMALL_PCB_Y`, and `STACK_HEIGHT_ABOVE_MAIN`
- `USB_CENTER_Y`, the centre of the USB-C receptacle measured along the 21 mm
  PCB edge from the front corner
- `USB_CONNECTOR_REACH`, from the PCB edge to the front of the Type-C shell

The model has separate `Bottom tray` and `Top lid` groups. Export each group as
its own STL. The lid is displayed next to the tray with its open side up;
rotate it 180 degrees around its long axis before placing it on the tray.

For the first fit test, print the bottom tray at normal quality. If the lid is
too tight, increase `LID_CLEARANCE` from `0.30` to `0.40` mm. If the PCB does
not slide into the tray easily, increase `PCB_CLEARANCE` from `0.6` to `0.8`
mm.
