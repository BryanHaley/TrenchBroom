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
6. **`query.leaks` before calling any area done.** A map open to the void will not
   compile, and the hole is invisible from inside - see §0b.
7. `nav.reachable` from the player start before calling a layout done.
8. **Dress it (§8).** A blocked-out level is not a finished one; this is where most of the
   believability lives.
9. Only then texture and light.

### 0b. Two ordering rules that bite

- **A corridor must fit inside the wall face it pierces.** `build.connect` cuts its
  opening from its own cross-section, so a corridor placed off-centre in a room's arm
  overhangs the corner and the cut takes a bite out of the *adjacent* wall - a hole to the
  void that cannot be seen from inside. Check the arm's extent and centre the corridor in
  it; `build.connect` warns when the opening overhangs, and `query.leaks` with `from`
  traces the escape route to the hole.
- **Build every deck before you build any railing.** `railings: "auto"` reads the map at
  the moment it runs, so a catwalk built before the one that joins it will rail across the
  junction and fence off the connection. Build decks with `railings: "none"`, then a second
  pass with `deck: false, railings: "auto"`.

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

## 6b. Colour and material — what they do to a space

Two things the geometry cannot do for you.

**Colour changes perceived size.** Warm and dark tones *advance* — they close in and make a
space feel smaller. Cool and light tones *recede* — they retreat and make it feel larger.
So: a corridor feels less like a tunnel with an advancing colour on its **short end walls**;
a low space feels taller in receding colours; a too-tall space can be brought down with an
advancing colour on the ceiling and upper walls. Shared colours **link and unify** adjacent
spaces, which is how a level reads as one building.

**Neutral schemes need texture.** *"Schemes using neutral colours can be calming and less
vibrant, but need variety of texture and contrast to avoid becoming bland."* An all-grey
industrial interior is a legitimate choice and the default failure state at the same time —
the difference is whether the greys differ in texture and value.

**One accent does a lot.** *"Accent colours (small amounts of contrasting colour) can lift
an otherwise ordinary scheme and transform it into something special."* A single red alarm
lamp or yellow hazard stripe in a neutral field is worth more than a fourth grey.

**Materials should be few, honest and doing different jobs.** *"A diverse but harmonious
selection of materials that beautifully express their natural features provide a richness
to the scheme that in some cases obviates the need for superfluous decoration."* Two or
three in view, each with a role — floor, wall, structure. And the discord is the point
here: clinical tile against butchery is exactly the kind of tension that *"peaks our
interest"*.

---

## 6c. Space versus place

> *"A space is physical, it has dimensions... A place is somewhere that activities, events
> and occasions happen."* — and *"impressionable places are strongly remembered; they have
> significant characteristics, sounds, textures, events that make them memorable."*

Every room should be able to answer: **what event is this an arena for**, and **what is the
one characteristic someone would name it by**. A room that cannot answer both is a space,
and the player will neither remember it nor navigate by it. This is the difference between
a level made of rooms and a level made of places.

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

## 8. Dressing — turning a space into a place

**This is the step most likely to be skipped and the one that decides whether the level
reads as real.** A correctly proportioned, well-lit, watertight room with nothing in it is
still an empty room. The books are blunt about it: a place is *"somewhere that activities,
events and occasions happen"*, and it is remembered for *"significant characteristics,
sounds, textures, events"*. None of those are geometry.

### Why blank walls look wrong

A real wall is never one flat plane. It has a base, a field, a top, and services crossing
it. Nothing about a bigger texture fixes a blank wall, because the problem is that there is
nothing on it at a size the player can measure themselves against.

The two cheapest fixes, in order of value:

- **`build.trim`** — a band round the room at a height. A dado at 56-64, a high band near
  the ceiling springing, a kick plate at 8-16. Pass the room's own footprint; the band
  straddles the wall face so half is buried. One band changes a wall from a texture into a
  surface with a size. It probes for the wall behind it and **leaves gaps where the
  openings are** (`skip_openings`, on by default) - a band run blindly round a footprint
  marches across every doorway and, at waist height, physically blocks it. Check
  `gaps_left_for_openings` in the response: a room with doorways at that height should
  report more than zero.
- **`build.pipes`** — a bundle of pipes along a wall with brackets. Services on display are
  the signature of industrial space: they give the wall a datum, the brackets give it a
  rhythm, and the round forms catch light differently from the flat wall behind.

### Props: the things the room is *for*

`build.prop` builds low-resolution furniture to fill a box:

| | |
|---|---|
| `table` `bench` `block` | work surfaces - the default furniture of any working room |
| `shelf` | open racking |
| `drum` `tank` | barrels and process vessels |
| `cabinet` | lockers, electrical cabinets |
| `bin` `trolley` | totes, wheeled bins, sack trucks |
| `panel` | wall control panel with an inset screen |
| `saw` | band saw - the signature machine of a cutting room |
| `hook` | hanging hook for a carcass rail |

Give it `position` + `size` (or `bounds`) and it fills that box, so you place furniture by
saying where it goes rather than by tuning parameters. `angle` scatters things off the
grid, which is most of what makes a room look used rather than arranged.

**Pick props by what the room is for.** A meat plant is not a set of grey halls: it is a
kill floor with hooks and a rail, a cutting room with a saw and blocks and stainless
tables, a grinder room with a hopper feeding a pit, a chiller with racking and totes, a
plant room with tanks. Three or four right props name a room; twenty generic ones do not.

### Half-Life textures are mostly *prop* textures

This is easy to miss and it matters. The HL texture set is full of materials made for
objects, not surfaces - `+0FUSEBOX`, `LAB1_PANEL1`, `LAB1_PANELG`, `OUT_BOX2*`,
`C3A1_CRATE*`, `XCRATE*`. They are the wrong size and the wrong pattern for a wall, and
exactly right on a cabinet, a machine housing or a drum. Search the catalogue for
"machine", "box", "panel", "crate" when dressing, not for "wall".

**Props almost always need their UVs fitted.** A 96x128 panel texture at scale 1 on a
52-unit-tall table renders as noise - the eye reads a shimmering blank slab, not a work
surface. Pass `uv: "fit"`, or select the prop materials afterwards and run
`face.uv action: "auto_fit"`. This is the difference between a prop that reads and one
that looks like untextured geometry.

The reverse mistake is worse and much harder to see: **a detail texture used as a wall.**
`query.materials` reports every material's pixel size, and it is worth reading before
committing one to a big surface. `GENERIC86` is 16x32 - two bolt heads on dark metal. It
is perfect on a pipe bracket and catastrophic on a wall, where it tiles sixty times across
and dissolves into grey static. That single mistake, repeated across three room shells, is
most of what "the texturing is hideous" means in practice.

Rule of thumb: **a wall material is at least 128px and carries a feature at that scale** -
a panel joint, a recess, a course line - so tiling gives the wall a rhythm the eye can
measure the room against. Below about 64px you have a trim or a prop texture. Swapping
three room shells from `GENERIC86` to a 128px panel material changed those rooms more than
any amount of extra geometry would have.

**A prop must contrast with what is behind it.** A steel rack in the same material as the
wall it stands against is invisible - the silhouette is there and the eye never separates
it. Pale walls want dark fittings and dark walls want pale ones; this is a legibility
requirement, not a taste one, and it is easy to check in the screenshot.

### The industrial vocabulary

Work down this list per room; three or four items is usually enough to transform it.

| Layer | What it looks like |
|---|---|
| **Wall articulation** | dado band, kick plate, high band, corner guards, recesses |
| **Services** | pipe runs at high level, vertical drops, conduit, cable trays, valves |
| **Ceiling** | beams (`design.bays` with `columns: false`), ducts, light housings |
| **Floor** | drain channels and gratings, hazard stripes, kerbs, bollards |
| **Function-specific** | the thing the room is *for* — hooks and rails, a grinder, lockers, cages, tanks, a control panel |
| **Story** | blood and stains where the work happened, damage, an abandoned task, a body |

The function-specific row is the one that makes a room nameable. A room with pipes and a
dado is a generic industrial room; the same room with a bank of lockers is *the locker
room*, and the player will navigate by it for the rest of the level.

### Prefabs

`prefab.place` remaps materials that the prefab names bare (`BCRATE02`) onto whatever the
map has them under (`halflife/BCRATE02`). Without that a prefab arrives as a featureless
grey mass that reads as unfinished geometry - so if a placed prefab looks like a blank box,
check `remapped_materials` and `missing_materials` in the response before assuming the
prefab is bad. It also takes `collide`, because a prefab is dropped at a position worked
out from a plan that knows nothing about what is already standing there.

**Audit for unresolved materials before you call a map finished.** An unresolved name is
invisible to the obvious check: `query.materials used_only` lists what the material manager
*resolved*, so a face pointing at a name that does not exist simply never appears in it. The
faces render as blank grey and read as unfinished geometry. Scan the saved `.map` instead -
every face line names its material, and any name without the mod prefix (other than the
tool textures `SKIP`, `CLIP`, `ORIGIN`) is unresolved:

```
grep -o '^([^)]*)([^)]*)([^)]*) [^ ]*' the.map | awk '{print $NF}' | sort | uniq -c
```

Fixing them is one `select action: "faces" material: "<bare>"` plus `face.attributes` per
name - and a material-only face selection is deliberately map-wide, which is exactly what
you want here. One such sweep on the meat plant repaired 616 faces across 27 names.
`NULL` is Half-Life's don't-render marker and has no texture; map it to `SKIP`, which is
what this game config declares for the same purpose.

### The test

After dressing, take a screenshot at eye height and ask the three questions from
`screenshot-review.md`: what is this place for, where do I go next, would I recognise it
again. If the answer to the first is "a room", keep dressing.

---

## 8b. Tool textures

Brushes that are invisible at runtime must carry a tool texture, not a real one:

| Brush | Material |
|---|---|
| `trigger_*` volumes | `SKIP` |
| `func_ladder`, `func_monsterclip` | `CLIP` |
| rotation pivots | `ORIGIN` |

`entity.create` applies these automatically from the classname - pass `tool_material` to
override. A trigger carrying a real texture costs compile time and lightmaps for faces
nobody will ever see, and fills the editor with large solid-looking boxes that hide the
geometry behind them.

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

## 10. Judging what you built — a required step, not an optional one

**After any substantial change, run both halves of the self-check before reporting the
work as done.** Not a final polish pass: this is how the defects get found at all. The two
halves catch disjoint sets of problems and neither substitutes for the other.

### The structural half — three commands, every time

```
query.leaks                              -> sealed: true, leaking_cells: 0
nav.reachable from: <player start>       -> unreachable: []
query.validate from: <player start>      -> no overlaps you did not intend
```

`unreachable: []` is the pass condition, and nothing weaker will do. Run it from the
player start, not from wherever you were working: a level can be watertight, well lit and
beautifully dressed and still be **four disconnected islands**, and you will not notice,
because every room you walk the camera through looks finished. The meat plant reached that
state — half the level unreachable — while every individual room screenshotted well.

When `nav.reachable` reports an area unreachable, `nav.path` to a point inside it and read
`closest_approach`: that is where the missing connection belongs. Then `query.clearance`
on the volume in front of the opening tells you what is standing in it.

### The reading half — screenshot every area you touched

Geometry checks prove a space *works*; only looking at it proves it *reads*. Take a
screenshot at eye height along the route and work through **`screenshot-review.md`** in
this directory. Every one of these was invisible to the geometry checks and obvious in a
screenshot within seconds:

- prop textures rendering as shimmering noise because the material was made for a wall
- a 16x32 bolt texture tiled across a 500-unit wall as grey static
- a trim band running straight across a doorway
- a locker parked in an opening
- a steel rack the same colour as the wall behind it, so it read as nothing at all
- a room full of correct, well-lit, watertight geometry that still said nothing about what
  it was for

The loop is: **change → structural check → screenshot each area at eye height → run the
checklist → fix → re-shoot.** Budget for it; it is usually where the real work turns out
to be.

### Two failures that only the pair of checks catches

**A prop parked in a doorway.** A rack, a locker or a stack of crates set against a wall
beside a door looks completely correct in a screenshot — that is where such things go —
and severs the level. It is only visible as a hole in `nav.reachable`. Three separate
racks were doing this in the meat plant, each one cutting off everything beyond it. When
you dress a room, dress the walls **between** the openings, and re-run reachability
afterwards.

**A room that was built but never opened.** `build.room` on a footprint with internal
partitions will happily produce a chamber with no door. It is sealed, lit, textured and
completely inaccessible, and it looks fine from outside. `nav.path` into every chamber you
created, not just into every room.

### A trap when tidying up floors

`build.room` lays a non-rectangular footprint's floor and ceiling as **triangulated
prisms**, and every prism's bounding box is the whole footprint's box. Two complementary
halves therefore look like perfect duplicates by bounds, and `pick.point` at the box centre
reports *both* as containing it, because the centre sits on the diagonal they share. Delete
one on that evidence and you punch a triangular hole in the floor.

`query.leaks` will not save you: the space under a floor is inside the shell already, so a
hole in it leaks nothing. The checks that do catch it are `pick.ray` straight down from a
few **off-centre** points, and looking at the room.

`query.validate` classifies overlaps for exactly this reason. It gates on real volume
intersection and reports `duplicate_brush` and `contained_brush` — which are always worth
deleting — ahead of plain `overlapping_brushes`, most of which are trim meeting the wall it
is mounted on and are meant to be there. Trust that classification rather than comparing
bounding boxes yourself.

Where the prisms genuinely do overlap each other, they z-fight, and it shows as a hard-edged
black wedge lying across the floor. The safe repair is not to delete pieces one at a time
but to delete the whole footprint's floor and relay it as two or three **abutting**
cuboids - then `pick.ray` down at several points to prove the coverage before moving on.

---

## 11. The commands, by what they are for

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
- `query.leaks from` — is the shell watertight, and if not, the route the void takes to
  get out. Where that path crosses what should be a wall is the hole.

**Build**
- `build.connect from to` — corridor plus the opening it needs, cut from its own volume,
  self-verified. The default way to join two spaces.
- `build.room` with `footprint` — L, T, U, cross, trapezoid or explicit points.
- `design.bays bounds module` — structural frame: columns and beams on a module.
- `build.catwalk` with `railings: "auto"` and `supports: true`.
- `build.doorway` — carves through groups (it works on the geometry, not the selection).
  `clear` (default 16) extends the cut past the wall on both sides so trim and pipes that
  project from the wall face go with it instead of being left barring the way.
- `build.trim` / `build.pipes` — wall bands and services: the two cheapest things that
  stop a room reading as an empty box (§8).
- any builder with `collide: "trim"` — geometry that resolves its own conflicts.

The navigation field is cached and rebuilt automatically when the map changes, so calling
`nav.path` repeatedly during a build is cheap after the first call.

### Agent model

`nav.*` and `query.validate` default to a Half-Life player: 72 tall, 32 wide, 18-unit
step, 384-unit survivable drop, sampled on a 16-unit grid. Override `agent_height`,
`agent_radius`, `step_height`, `max_drop` and `cell_size` to test a different body — a
crouching player, a headcrab, a wheeled train.

Three things to know about how it reads a map:

- **Clearance is measured from a stride above the floor**, so a step is not a wall. A
  16-unit kerb does not block movement; a wall does.
- **Roofs are standable.** The field includes the outside top surface of a sealed
  building. It will show as unreachable, which is correct, but it inflates
  `standable_spans` — compare `reached_spans` against the areas you care about rather than
  against the total.
- **Doors are openings, not walls.** `func_door`, `func_door_rotating` and
  `func_wall_toggle` do not block, because in a Half-Life-style level a door in a doorway
  *is* how two rooms connect, and counting one as solid reports everything behind it as
  unreachable. Moving platforms are deliberately still solid: a `func_plat` or
  `func_train` at rest is usually the floor the player is standing on, and ignoring it
  would delete real standing room.

### Two sharp edges in the command layer

- **`select action: "faces"` with only `material` is map-wide.** That is the right
  behaviour for a material sweep and a disaster otherwise: add `ids` or `bounds` whenever
  you mean a few brushes. All four filters (`material`, `facing`, `ids`, `bounds`) narrow
  together. Retexturing 500 faces across the whole map because the id list was ignored is
  a five-minute recovery if you notice and a ruined map if you save first.
- **`map.undo` does nothing inside `tb_batch`.** The batch holds an open transaction and
  you cannot undo into one; it returns `undone: []` and no error. Call it as a standalone
  command. `map.status` reports the true `can_undo` and `next_undo`, so check there rather
  than trusting a batched undo's own report.
