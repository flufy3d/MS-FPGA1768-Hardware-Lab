"""
Parametric 40 mm fan shroud for the Microsoft 1768 FPGA card (desktop use).

Airflow: the fan sits just past the INTERNAL end of the card (the end away
from the PCIe bracket). It blows lengthwise over the OCuLink / NIC-heatsink
area and through the FPGA heatsink fins toward the bracket end.

Layout (side view, air flows left -> right):

   fan | transition (has floor) | hood over board (no floor, PCB is floor) | sleeve over FPGA heatsink
       ^                        ^ board internal edge (X=0)                ^ FPGA heatsink end (X=hs_dist)

Coordinate system (mm):
  X = along the card, airflow direction. X=0 is the board's internal edge.
  Y = across the card, +Y toward the card's top edge (away from PCIe fingers).
      Y=0 is the FPGA heatsink centre line.
      NOTE: with Z up this is a left-handed frame, so the finished geometry is
      mirrored in Y at export. In the exported files +Y points toward the
      PCIe fingers.
  Z = up from the PCB top surface (Z=0).

Run:  freecad.cmd fan_shroud.py      (from this folder)
Outputs: fan_shroud.FCStd (shroud + card reference), fan_shroud.step, fan_shroud.stl

All card dimensions are measured (see measure_guide.png for A and B).
"""
import os
import FreeCAD as App
import Part
import Mesh

P = dict(
    # ---- Card, measured --------------------------------------------------------
    hs_w=90.0,          # FPGA heatsink width across the card
    hs_h=15.0,          # FPGA heatsink height above PCB top (NIC heatsink same)
    hs_dist=44.0,       # board internal edge -> FPGA heatsink internal end
    hs_to_top=7.0,      # heatsink -> card top edge (at heatsink)
    hs_to_bottom=15.0,  # heatsink -> PCIe finger bottom edge
    pcb_t=1.6,          # PCB thickness

    mh_from_edge=10.5,  # measured mounting hole centre -> board internal edge
    mh_from_hs_top=11.0,  # measured mounting hole centre -> heatsink top-edge line

    # ---- Card, internal-end board outline (see measure_guide.png) -------------
    mh_to_top_edge=7.0,   # measured A: mounting hole centre -> board top edge
                          #     (the lowered edge of the internal section)
    step_from_edge=36.0,  # measured B: board internal edge -> corner where the top
                          #     edge steps up to the 4-pin header tab
    bot_edge_from_hs=2.5, # measured C: heatsink bottom (PCIe-side) edge line ->
                          #     board bottom edge in the internal section. Print #1
                          #     suggests the edge may be ~1 mm further in; the
                          #     hook reach below covers both cases.

    # ---- Inductor under the top-side sleeve wall (measured on print #1) --------
    ind_from_step=11.5,   # step corner (B) -> inductor, along the card
    ind_len=6.0,          # inductor size along the card
    ind_h=3.0,            # inductor height above PCB
    ind_clear=0.6,        # extra room around it
    ind_x_extra=1.0,      # print #2 fit: notch starts 1 mm earlier
    top_tab_gap=2.0,      # floor strip stops this far before the board step (print #2: was 1.0)

    # ---- Lip that hooks under the PCB bottom edge -------------------------------
    lip=True,
    lip_x0=8.0,           # start, measured from the board internal edge
    lip_len=20.0,         # length along the card
    lip_t=1.6,            # thickness of the lip's outer wall and hook
    lip_edge_gap=0.7,     # gap between lip and the PCB edge
    lip_slot=2.1,         # PCB thickness + play (print #2 needed filing at 1.7)
    lip_hook=2.0,         # how far the hook reaches in past the measured edge
    lip_land=2.0,         # width of the pad resting on the clear PCB edge strip

    # ---- Fit -------------------------------------------------------------------
    clearance=0.5,      # gap per side around heatsink, and above it
    wall_lift=1.0,      # side walls stop this far above PCB to clear SMD parts
    edge_gap=2.0,       # gap between transition and board edge (NIC heatsink overhang)
    sleeve_len=8.0,     # how far the hood slides over the FPGA heatsink end

    # ---- 40 mm server fan --------------------------------------------------------
    fan_size=40.0,
    fan_bore=38.0,
    fan_hole_pitch=32.0,
    fan_hole_d=3.4,     # M3 / standard fan screw clearance

    # ---- Shroud --------------------------------------------------------------------
    wall=2.0,
    flange_t=3.0,
    transition_len=25.0,
    top_floor_strip=True,   # close the gap above the stepped top board edge
    mount_post=True,        # post down to the board mounting hole, #6-32 PC screw from below
    post_d=9.0,             # square post size; 3 mm walls around the hole
    post_pilot_d=3.0,       # pilot for a #6-32 PC case/motherboard screw
                            # (self-tapping into plastic); 2.5 cracked print #1
    post_pilot_depth=13.0,  # deep enough that the screw never bottoms out
)


# derived: how far the internal-section top edge sits below the heatsink top
# line, and the X length of the header tab next to the heatsink end
P["top_step"] = P["mh_from_hs_top"] - P["mh_to_top_edge"]
P["top_tab_len"] = P["hs_dist"] - P["step_from_edge"]


def rect_wire(x, y0, y1, z0, z1):
    pts = [App.Vector(x, y0, z0), App.Vector(x, y1, z0),
           App.Vector(x, y1, z1), App.Vector(x, y0, z1)]
    return Part.makePolygon(pts + [pts[0]])


def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, App.Vector(x0, y0, z0))


def build(p):
    fs, w, c = p["fan_size"], p["wall"], p["clearance"]
    iy = p["hs_w"] / 2 + c          # inner half-width of duct
    ih = p["hs_h"] + c              # inner height of duct
    oy, oh = iy + w, ih + w

    x_tr1 = -p["edge_gap"]                    # transition end
    x_tr0 = x_tr1 - p["transition_len"]       # transition start / flange face
    x_fl0 = x_tr0 - p["flange_t"]             # fan side of flange
    x_end = p["hs_dist"] + p["sleeve_len"]    # sleeve end over heatsink

    # fan: bottom of frame flush with the transition floor underside
    fzc = fs / 2 - w

    # --- fan flange --------------------------------------------------------------
    flange = box(x_fl0, x_tr0, -fs / 2, fs / 2, fzc - fs / 2, fzc + fs / 2)
    flange = flange.cut(Part.makeCylinder(p["fan_bore"] / 2, p["flange_t"] + 2,
                                          App.Vector(x_fl0 - 1, 0, fzc), App.Vector(1, 0, 0)))
    hp = p["fan_hole_pitch"] / 2
    for sy in (-1, 1):
        for sz in (-1, 1):
            flange = flange.cut(Part.makeCylinder(
                p["fan_hole_d"] / 2, p["flange_t"] + 2,
                App.Vector(x_fl0 - 1, sy * hp, fzc + sz * hp), App.Vector(1, 0, 0)))

    # --- transition: 40x40 fan -> wide flat duct, closed floor ----------------------
    fi = fs / 2 - 1.0   # 1 mm wall at the fan face so the bore isn't blocked
    outer = Part.makeLoft([rect_wire(x_tr0, -fs / 2, fs / 2, fzc - fs / 2, fzc + fs / 2),
                           rect_wire(x_tr1, -oy, oy, -w, oh)], True, True)
    inner = Part.makeLoft([rect_wire(x_tr0 - 0.01, -fi, fi, fzc - fi, fzc + fi),
                           rect_wire(x_tr1 + 0.01, -iy, iy, 0, ih)], True, True)
    duct = outer.cut(inner)

    # --- hood over board + sleeve over heatsink (open bottom) ------------------------
    lift = p["wall_lift"]
    hood = box(x_tr1, x_end, -oy, oy, lift, oh).cut(
        box(x_tr1 - 1, x_end + 1, -iy, iy, lift - 1, ih))

    # floor over the gap above the stepped-down top board edge
    if p["top_floor_strip"]:
        y_edge = p["hs_w"] / 2 - p["top_step"]    # board top edge in internal section
        strip = box(x_tr1, p["hs_dist"] - p["top_tab_len"] - p["top_tab_gap"],
                    y_edge + 1.0, oy, -w, 0)
        # join it to the side wall
        strip = strip.fuse(box(x_tr1, p["hs_dist"] - p["top_tab_len"] - p["top_tab_gap"],
                               iy, oy, -w, lift + 0.01))
        hood = hood.fuse(strip)

    # mounting post down to the board's mounting hole
    if p["mount_post"]:
        px = p["mh_from_edge"]
        py = p["hs_w"] / 2 - p["mh_from_hs_top"]
        r = p["post_d"] / 2
        # square post (print with support under it when printing fan-down)
        post = box(px - r, px + r, py - r, py + r, 0, ih + 0.01)
        post = post.cut(Part.makeCylinder(p["post_pilot_d"] / 2, p["post_pilot_depth"],
                                          App.Vector(px, py, -0.01)))
        # 0.5 mm entry chamfer so the screw starts straight
        post = post.cut(Part.makeCone(p["post_pilot_d"] / 2 + 0.5, p["post_pilot_d"] / 2, 0.5,
                                      App.Vector(px, py, -0.01)))
        hood = hood.fuse(post)

    # lip hooking under the PCB bottom edge (PCIe side, -Y in build coords)
    if p["lip"]:
        ye = -(p["hs_w"] / 2 + p["bot_edge_from_hs"])     # PCB bottom edge
        x0, x1 = p["lip_x0"], p["lip_x0"] + p["lip_len"]
        yo = ye - p["lip_edge_gap"] - p["lip_t"]           # lip outer face
        zb = -p["lip_slot"]                                # hook top = PCB underside
        lip = box(x0, x1, yo, ye - p["lip_edge_gap"], zb - p["lip_t"], lift + 2.0)  # outer wall
        lip = lip.fuse(box(x0, x1, yo, ye + p["lip_hook"], zb - p["lip_t"], zb))   # hook
        lip = lip.fuse(box(x0, x1, yo, ye + p["lip_land"], 0, lift + 2.0))         # land on PCB
        lip = lip.fuse(box(x0, x1, yo, -iy, lift, lift + 2.0))                     # bridge to wall
        # Fit by hooking the lip under the edge first, then rotating the shroud
        # down onto the board; no lead-in so the hook's top face stays flat.

        # Printed fan-down, +X is up: taper the lip's fan-side end at 45 deg so
        # it grows out of the wall instead of starting as a flat overhang.
        # Remove x < x0 + (distance below the wall bottom) ...
        big = 200.0
        rz = Part.Face(Part.makePolygon([
            App.Vector(x0 + lift + big, 0, -big), App.Vector(x0 + lift - big, 0, big),
            App.Vector(x0 - big, 0, big), App.Vector(x0 - big, 0, -big),
            App.Vector(x0 + lift + big, 0, -big)])).extrude(App.Vector(0, 2 * big, 0))
        rz.translate(App.Vector(0, -big, 0))
        # ... and x < x0 + (distance outside the wall's outer face)
        ry = Part.Face(Part.makePolygon([
            App.Vector(x0 + big, -oy - big, 0), App.Vector(x0, -oy, 0),
            App.Vector(x0 - big, -oy, 0), App.Vector(x0 - big, -oy - big, 0),
            App.Vector(x0 + big, -oy - big, 0)])).extrude(App.Vector(0, 0, 2 * big))
        ry.translate(App.Vector(0, 0, -big))
        lip = lip.cut(rz).cut(ry)
        hood = hood.fuse(lip)

    shape = flange.fuse(duct).fuse(hood)

    # notch in the top-side sleeve wall for the inductor next to the heatsink end
    ix0 = p["step_from_edge"] + p["ind_from_step"] - p["ind_clear"] - p["ind_x_extra"]
    shape = shape.cut(box(ix0, x_end + 1, p["hs_w"] / 2 - 0.5, oy + 1,
                          -1, p["ind_h"] + p["ind_clear"]))

    return shape.removeSplitter()


def card_reference(p):
    """Rough card model for visual fit checks only (not exported)."""
    hs_len = 60.0
    top = p["hs_w"] / 2 + p["hs_to_top"]
    bot = -p["hs_w"] / 2 - p["hs_to_bottom"]
    pcb = box(p["hs_dist"] - 2, p["hs_dist"] + hs_len + 40, bot, top, -p["pcb_t"], 0)
    pcb = pcb.fuse(box(0, p["hs_dist"], -p["hs_w"] / 2 - p["bot_edge_from_hs"],
                       p["hs_w"] / 2 - p["top_step"], -p["pcb_t"], 0))
    # 4-pin header tab next to the heatsink end, up to the heatsink top line
    pcb = pcb.fuse(box(p["hs_dist"] - p["top_tab_len"], p["hs_dist"],
                       0, p["hs_w"] / 2, -p["pcb_t"], 0))
    hs = box(p["hs_dist"], p["hs_dist"] + hs_len, -p["hs_w"] / 2, p["hs_w"] / 2, 0, p["hs_h"])
    nic = box(0, 36, -p["hs_w"] / 2, -p["hs_w"] / 2 + 42, 0, p["hs_h"])
    # inductor next to the heatsink end, under the top-side sleeve wall
    ix = p["step_from_edge"] + p["ind_from_step"]
    ind = box(ix, ix + p["ind_len"], p["hs_w"] / 2, p["hs_w"] / 2 + 2.5, 0, p["ind_h"])
    hs = hs.fuse(ind)
    return pcb, hs, nic


if __name__ in ("__main__", "fan_shroud"):   # freecad.cmd imports it as a module
    here = os.path.dirname(os.path.abspath(__file__))
    # The build coordinates above are left-handed relative to the real card
    # (component side up, +X toward bracket, +Y toward top edge). Mirror Y so
    # the exported part matches the physical card instead of its mirror image.
    def unmirror(s):
        return s.mirror(App.Vector(0, 0, 0), App.Vector(0, 1, 0))

    shape = unmirror(build(P))
    print("valid:", shape.isValid(), "solids:", len(shape.Solids),
          "volume mm3:", round(shape.Volume, 1))
    bb = shape.BoundBox
    print("size X %.1f  Y %.1f  Z %.1f" % (bb.XLength, bb.YLength, bb.ZLength))

    pcb, hs, nic = (unmirror(s) for s in card_reference(P))
    for name, s in (("FPGA heatsink", hs), ("NIC heatsink", nic), ("PCB", pcb)):
        print("interference with %s: %.2f mm3" % (name, shape.common(s).Volume))

    doc = App.newDocument("fan_shroud")
    doc.addObject("Part::Feature", "FanShroud").Shape = shape
    for name, s in (("Ref_PCB", pcb), ("Ref_FPGA_heatsink", hs), ("Ref_NIC_heatsink", nic)):
        doc.addObject("Part::Feature", name).Shape = s
    doc.recompute()
    doc.saveAs(os.path.join(here, "fan_shroud.FCStd"))
    shape.exportStep(os.path.join(here, "fan_shroud.step"))
    Mesh.Mesh(shape.tessellate(0.05)).write(os.path.join(here, "fan_shroud.stl"))
    print("written to", here)
