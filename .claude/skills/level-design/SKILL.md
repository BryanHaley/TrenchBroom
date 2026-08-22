---
name: level-design
description: How to lay out a map so the spaces read as designed and actually work - human scale, proportion, ordering systems, route and enfilade, served/servant planning, structural bays, layered lighting, and the MCP commands that implement and verify each of them. Use when building or reworking level geometry, when rooms feel like boxes, when connections or catwalks look wrong, or when checking that a layout is walkable.
---

# Level design

Distilled from Simon Dodsworth, *The Fundamentals of Interior Design*, and Lloyd Jones,
*The Fundamentals of Architecture*, and turned into rules that hold in Quake units with
the commands that apply and check them.

The failure this exists to prevent is not ugly geometry. It is geometry that was built by
arithmetic — each room correct on its own, none of them meeting — and it looks exactly like
what it is.

---

## 0. The workflow that avoids the classic failures

Do these in order. Most of the defects that show up in a screenshot are cheaper to catch
one command earlier.

1. **Save the map to a real file first.** An untitled document does not autosave. A crash
   loses everything.
2. Block out rooms with `build.room` (use `footprint`, not `bounds`, for anything that
   should not be a box).
3. **Join them with `build.connect`, never by placing a hallway next to a wall.** It cuts
   the opening from the corridor's own volume, so the hole and the corridor are the same
   shape by construction, and it reports whether the result is walkable.
4. **Check before you place, not after.** Anything that repeats across a space - columns,
   posts, props, prefabs - is placed on a rule, and a rule does not know what is already
   standing there. `query.clearance` answers "what is in this volume?" before you commit;
   every builder also takes `collide` (see §9).
5. `query.validate` with `from` set to the player start, after each area.
6. `nav.reachable` from the player start before calling a layout done.
7. Only then detail, texture and light.

Never assume a connection. `nav.path` costs one call and answers it exactly.

---

## 1. Human scale — the numbers everything hangs off

The player is the module. In Quake units:

| | units |
|---|---|
| player height / width | 72 / 32 |
| eye height | 56 |
| crouched height | 36 |
| step-up without jumping | 18 |
| comfortable stair rise / run | 8–16 / 16–24 |

| element | works at | notes |
|---|---|---|
| doorway | 64–96 w × 112–128 h | narrower reads as a hatch, wider as an opening in a wall |
| corridor | 96–160 w | past ~192 it stops reading as a corridor |
| ceiling, ordinary room | 128–192 | |
| ceiling, industrial hall | 256–512 | |
| catwalk deck | 96–144 | 64 is a plank, 192 is a floor |
| railing height | 44–56 | at 48 it sits below eye level and does not block the view |

**Ergonomics is about effort, not only fit.** Circulation between two low things can be
tighter than between two tall ones without feeling restricted — think in volume, not floor
area. A 96-wide gap between waist-high crates is generous; the same gap between two full
walls is a squeeze.

**Proxemics** (Hall): intimate / personal / social / public distances are real and they
set encounter design. A monster that appears inside personal distance is a shock; the same
monster at public distance is a problem to solve. Choose which one you are building.

`design.critique` measures every room against this and says how it will read.

---

## 2. Proportion — how to stop building boxes

Proportion is the relationship of the parts to the whole, judged **against the shorter
side**. Widening a room therefore changes how tall it feels.

- **Golden section, 1 : 1.618.** A reliable plan ratio when nothing else suggests one.
- **Fibonacci** (…13, 21, 34, 55, 89, 144, 233…) for a set of related sizes that step
  naturally — bay widths, stair landings, window heights.
- **Manufactured sizes — the most useful system here.** In real construction the material's
  size becomes the module. Ours is the *texture*: 64, 128, 256. Build room dimensions,
  wall heights and trim bands in multiples of the texture size and everything tiles
  without a seam, for free. **A 48-unit railing panel carrying a 128-pixel texture will
  always show an arbitrary slice of it** — either change the height to 64, or pass
  `uv: "fit"` to scale the material onto the face.

Le Corbusier, when his assistants could not make the Modulor work: *"if it doesn't work,
don't use it."* A proportioning system is a tool for making decisions, not an authority.

**The cube test.** A room equal in all three directions reads as a box. Break it with a
plan shape that is not rectangular, a ceiling that changes height, or a floor that steps.
`design.critique` flags near-cubic rooms and rooms that are square in plan.

---

## 3. Ordering systems — why a space reads as designed

Six devices, all of which have a direct level-design use:

- **Axis** — an imaginary line that organises the plan or the elevation. Doorways and
  windows placed on it become a composition rather than holes.
- **Datum** — a point, line or object everything else arranges around. A pipe run, a trim
  band, a conveyor rail or a catwalk at a constant height ties a long space together.
- **Balance** — symmetrical, radial or asymmetrical. Asymmetry needs strong elements
  balanced by other elements: a large area of plain wall balances a small area of intense
  detail.
- **Rhythm / repetition** — repeated features read as measurement and animate a space.
  Layer them: a "bass drum" rhythm of large elements (structural bays, columns) with a
  "hi-hat" rhythm of small ones (light fittings, rivets, panel joints) over it.
- **Emphasis / focal point** — *"focal points describe a path that the eye can follow
  around a space, giving sense and order."* This is how a player navigates without a
  marker. Put emphasis at the end of an axis, at a datum, or in deliberate opposition to
  the prevailing grid.
- **Unity / variety** — unify through one property (material, colour, shape, location) and
  vary the others. Uniformity is not unity; it is sterility.

`design.bays` lays a structural frame on a module, which gives you rhythm and a grid for
everything else to align to in one call.

---

## 4. Route — the part players actually experience

The architecture book groups all architecture under **geometry, form and route**. Route is
the one most often neglected in a blockout.

- **Enfilade** — a suite of rooms whose doorways line up, so the eye threads from end to
  end and several rooms become one vista. Cheap to arrange, transforms how large a level
  feels, and gives the player a direction without a sign.
- **Promenade** — the journey itself as the subject: ramps and stairs that connect
  movement to views. Villa Savoye is the canonical example.
- A door is *"often the most celebrated aspect of any elevation"*. Mark thresholds — a
  raised step, a change of material, a frame, a canopy. A hole in a wall is not a doorway.

`query.sightlines` sweeps the horizon from a point and reports the longest view and its
heading — that is where a vista wants a focal point. Pass `to` to check one specific
landmark is visible from where it needs to be.

---

## 5. Served and servant space (Kahn)

Sort every space into **served** — the rooms the level is about — and **servant** —
circulation, plant, storage, ducts, stairs. Servant space is allowed to be tight, dark,
irregular and unglamorous; that is precisely what makes the served spaces read as
generous when you arrive in them. A level that is uniformly generous feels like a
warehouse; one that is uniformly tight feels like a corridor crawl.

This is also the cheapest source of level-design pacing: alternate them.

---

## 6. Build it the way the building was built

Two structural systems, and they look different:

- **Solid construction** — load-bearing walls. Heavy, permanent, massive. Openings are
  punched through thick walls and have deep reveals. Rooms are cellular.
- **Frame construction** — columns and slabs, walls independent of structure (Le
  Corbusier's Dom-ino frame, and the "free plan" it made possible). Open spans, regular
  bays, infill panels and glazing. **This is what an industrial building is** — a factory,
  a warehouse, a meat plant.

If the space is industrial, put the frame in first with `design.bays`: columns on a
module, beams spanning between them. Everything else then has a grid to line up to, and
the repetition supplies the rhythm for free.

Things that must be true or the geometry reads as a mistake:

- A catwalk hangs from something or stands on something. `build.catwalk` with
  `supports: true` drops posts wherever there is a floor below to land on.
- A beam lands on a column or a wall.
- A railing guards a fall. **Railing along a wall is wrong** — it fences off the very
  connection the walkway was built to make. `railings: "auto"` probes the map and rails
  only genuine fall edges.
- A wall has thickness, and an opening through it shows that thickness.

---

## 7. Light — layers, not a wash

*"It is not necessary to flood a space with an even wash of light; in fact this will lead
to bland and uninspiring schemes... the contrast of light and shade is stimulating."*
That single sentence is most of survival-horror lighting.

Build in layers, each with a job:

| layer | job | in a Quake/HL map |
|---|---|---|
| **general / ambient** | enough to navigate; deliberately uneven | low-brightness `light`, or a small minlight |
| **accent / feature** | picks out an architectural feature — an alcove, a column | `light_spot` aimed at it |
| **task** | bright and local, where the player must *do* something | `light` over the button, the door, the terminal |
| **decorative** | visual interest rather than useful illumination | sprites, glows, emissive textures |
| **kinetic** | *"randomly variable by nature"* — flame, firelight | light `style` 1–11 (flicker, pulse, fire) |

Consequences worth stating:

- Dark is not the absence of a light entity; it is a *choice* made against a lit
  neighbour. Contrast needs both.
- Light where you want the player to go. A focal point that is lit is a signpost.
- Accent-light the structure you built in §6 — grazing light along a column or a beam is
  what makes a frame read as a frame.


---

## 9. Placement collisions — telling a joint from a blunder

Brushes are *supposed* to meet, so "do these two overlap" is a useless question on its
own. What separates a joint from a blunder is **where along the new piece the overlap
sits**:

| | | |
|---|---|---|
| **touching** | shares a face, no volume | how brushes are meant to meet |
| **joint** | overlaps at an *end* of the new piece | a post embedded in its floor, a beam bearing into a wall, a corner |
| **penetration** | overlaps in the *middle* of the new piece | it passes through something — this is the one that reads as nonsense |

Every builder takes `collide`:

- **`warn`** (default) — builds anyway and reports what it ran into. Silent when clean, so
  it costs nothing until there is something to say.
- **`skip`** — leaves the offending pieces out. Right for repeated independent elements;
  wrong for a room shell, where dropping a wall leaves a hole.
- **`trim`** — shortens the offending pieces so they stop at what they ran into. **This is
  usually the right answer for structure**: it turns a column speared through a catwalk
  into a column that stops underneath and holds it up. A vertical member always keeps its
  lower part, because a column carries load down to the ground; a horizontal member keeps
  whichever part is longer.
- **`refuse`** — fails the call and changes nothing.
- **`off`** — no check.

`joint_tolerance` (default 16, a wall thickness) is how close to an end an overlap may
reach and still count as a joint.

`query.clearance` asks the same question without building: pass `bounds`, or `position`
plus `size`, and it reports every hit classified the same way, plus the floor below and
whether the point is inside solid. Use it before placing a prefab or a one-off prop.

**Why this matters more than it sounds.** The failure mode is not that a single brush is
wrong; it is that a *rule* was applied blind. `design.bays` marches columns across a space
on a module and cannot see the catwalks already there. Checking at placement is what turns
that from a defect you find in a screenshot later into one the command resolves itself.

---

## 10. The commands, by what they are for

**Verify**
- `nav.path from to` — is there a walking route, and if not, exactly why. Reports the
  closest approach, which is where the missing connection belongs.
- `nav.reachable from` — everything reachable on foot, and by name which groups the
  player cannot get to. Run from the player start.
- `nav.build` — force/inspect the cached walkable height field.
- `query.validate from` — brushes sharing volume, plus unreachable areas.
- `query.sightlines from [to]` — longest views, and whether a target is visible.
- `design.critique` — proportion, scale and how each room will read.
- `query.clearance` — what is already in a volume, before you build there.

**Build**
- `build.connect from to` — corridor plus the opening it needs, cut from its own volume,
  self-verified. The default way to join two spaces.
- `build.room` with `footprint` — L, T, U, cross, trapezoid or explicit points.
- `design.bays bounds module` — structural frame: columns and beams on a module.
- `build.catwalk` with `railings: "auto"` and `supports: true`.
- `build.doorway` — carves through groups (it works on the geometry, not the selection).
- any builder with `collide: "trim"` — geometry that resolves its own conflicts.

The navigation field is cached and rebuilt automatically when the map changes, so calling
`nav.path` repeatedly during a build is cheap after the first call.

### Agent model

`nav.*` and `query.validate` default to a Half-Life player: 72 tall, 32 wide, 18-unit
step, 384-unit survivable drop, sampled on a 16-unit grid. Override `agent_height`,
`agent_radius`, `step_height`, `max_drop` and `cell_size` to test a different body — a
crouching player, a headcrab, a wheeled train.

Two things to know about how it reads a map:

- **Clearance is measured from a stride above the floor**, so a step is not a wall. A
  16-unit kerb does not block movement; a wall does.
- **Roofs are standable.** The field includes the outside top surface of a sealed
  building. It will show as unreachable, which is correct, but it inflates
  `standable_spans` — compare `reached_spans` against the areas you care about rather than
  against the total.
