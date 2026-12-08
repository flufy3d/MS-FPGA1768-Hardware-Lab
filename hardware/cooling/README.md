# 40 mm fan shroud for desktop use

> Status: reported (printed and fitted on this card; latest revision not yet printed)
> Source: measured on this card, designed in FreeCAD 1.1
> Last verified: 2026-11-20

The card is passively cooled and relies on server chassis airflow. On a desktop it needs a
fan. This shroud holds a standard **40 mm server fan** just past the card's internal end and
ducts its air lengthwise over the board, through the FPGA heatsink fins and out toward the
PCIe bracket.

The shroud covers the OCuLink connector and the Mellanox NIC heatsink area. That is
acceptable while the NIC is unused.

## Files

| File | What it is |
|------|------------|
| [fan_shroud.py](fan_shroud.py) | Parametric FreeCAD script; the source of truth |
| [fan_shroud.FCStd](fan_shroud.FCStd) | FreeCAD document: shroud plus a rough card reference model (PCB, FPGA and NIC heatsinks) |
| [fan_shroud.step](fan_shroud.step) | Shroud only, for other CAD tools |
| [fan_shroud.stl](fan_shroud.stl) | Shroud only, ready for the slicer |
| [measure_guide.png](measure_guide.png) | Where board measurements A and B are taken |
| [measure_guide_lip.png](measure_guide_lip.png) | Where board measurement C (PCB edge under the lip) is taken |

## Rebuilding

Edit the parameter dict `P` at the top of `fan_shroud.py`, then from this folder:

```bash
freecad.cmd fan_shroud.py
```

The script prints whether the solid is valid and its interference with the reference card
model (should be `0.00 mm3` for every part), then rewrites the FCStd, STEP and STL.

## Printing and fitting

- Print with the **fan flange on the build plate**. The PCB lip is tapered at 45° for this
  orientation.
- The screw post overhangs: use removable supports under it. Print with 4 or more
  perimeters, because the screw pushes along the layer lines.
- Fan: 40 mm, 32 mm hole pitch, M3 or fan screws (3.4 mm holes). It blows from the card's
  internal end toward the bracket.
- Fitting: hook the lip under the PCB edge on the PCIe side first, then rotate the shroud down
  onto the board. Fix it with a standard self-tapping PC case screw (#6-32 class) from below
  through the board's mounting hole into the post.

## Key dimensions (measured on this card)

| Parameter | Value | Meaning |
|-----------|-------|---------|
| `hs_w` | 90 mm | FPGA heatsink width across the card |
| `hs_h` | 15 mm | Heatsink height above the PCB (NIC heatsink is the same) |
| `hs_dist` | 44 mm | Board internal edge to FPGA heatsink |
| `mh_from_edge` / `mh_from_hs_top` | 10.5 / 11 mm | Mounting hole position |
| `mh_to_top_edge` (A) | 7 mm | See measure_guide.png |
| `step_from_edge` (B) | 36 mm | See measure_guide.png |
| `bot_edge_from_hs` (C) | 2.5 mm | See measure_guide_lip.png |
| `ind_from_step` | 11.5 mm | Inductor near the top corner, 6 mm long, 3 mm high |

## Revision history

| Date | Change |
|------|--------|
| 2026-11-18 | First version from measurements; fixed mirrored export |
| 2026-11-19 | Inductor notch, PCIe-side lip printable fan-down (print #1 feedback) |
| 2026-11-20 | Post support removed, pilot hole 2.5 → 3.0 mm (screw cracked the post) |
| 2026-11-20 | Top-corner steps 1 mm further back; lip slot 1.7 → 2.1 mm, edge gap 0.2 → 0.7 mm (print #2 needed filing). Not yet printed |
