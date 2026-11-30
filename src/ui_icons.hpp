#pragma once
// Carbon's tool glyphs: monochrome line drawings in the ink of whoever draws
// them (DESIGN.md "Tool icons are monochrome wireframe diagrams"). Every
// toolbar button, timeline chip and browser row draws one of these instead of
// a word; the word is the tooltip.
#include <imgui.h>

#include <cstdint>

namespace photon::icons {

enum class Icon : uint8_t {
    None,
    // model: create
    Sketch, Extrude, Revolve, Sweep, Loft, Box, Cylinder, Sphere, Torus, Cone,
    // model: modify
    Fillet, Chamfer, Shell, Draft, Hole, PushPull, Union, Subtract, Intersect, Split, Mirror,
    Pattern, Polar, Move, DeleteFace, Import,
    // curves and surfaces
    Curve, ControlCurve, Helix, Surface, Patch, PlanarSurface, ExtrudeCurve, RevolveSurface, Join, Cap,
    Thicken, OffsetSurface,
    // sketch: draw and edit
    Line, Rectangle, Circle, Arc, Slot, Spline, Polygon, SketchFillet, Trim, Offset, Project,
    Construction, Dimension,
    // sketch: constraints
    Coincident, Horizontal, Vertical, Parallel, Perpendicular, Tangent, Equal, Concentric, Midpoint,
    Symmetric, Fix, Collinear,
    // sketch session
    Finish, Discard, LookAt,
    // selection modes
    ModeObject, ModePoint, ModeEdge, ModeFace,
    // timeline transport
    First, Prev, Next, Last,
    // frames (aluminium rails)
    Rail, Bracket, Mount, RailGap, ConnCube, ConnCap, ConnFoot,
    // view layouts
    Layout1, Layout2, Layout4,
    // rows
    Eye, EyeOff, Plus, More, Parameter, Body, SurfaceBody, SketchRow, Chevron,
};

// Draw `icon` centred on `c`, fitting a `size` x `size` box. Two tones: the
// part the tool acts on is stroked in `ink`; the body it acts on is a solid
// shape in `tone`, by default `ink` taken down to a third of its value (so a
// selected orange chip gets a dark orange body, a white glyph a grey one).
// Strokes scale with the size (1.3 px at 18 px).
void draw(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 ink);
void draw(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 ink, ImU32 tone);
ImU32 tone_of(ImU32 ink);

} // namespace photon::icons
