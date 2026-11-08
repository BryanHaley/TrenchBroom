# Screenshot review — questions to ask a space you built

A companion to `SKILL.md`. That file says what to build; this one is how to judge whether
what you built is any good, using only a picture of it.

Sources: Simon Dodsworth, *The Fundamentals of Interior Design*; Lloyd Jones, *The
Fundamentals of Architecture*. Translated into questions that can be answered by looking,
and scoped to what we are actually making — a Half-Life-style survival-horror industrial
interior in Quake units, no physics toys, lit by hand.

---

## How to take the shot, or the answers are worthless

Most of these questions are about *perception*, and perception depends on where the eye is.

- **Stand where the player stands.** Camera at the floor height of the space plus ~56
  units (eye height), not a free-cam up in the roof. A god's-eye view answers "is the
  layout sensible", which is a different question and one `design.critique` and
  `nav.reachable` already answer better.
- **Look the way the player will be looking** — along the route, from the doorway they
  enter by. The first view of a room is the one that matters most.
- **Take two: the entry view and the working view** (from where the fight or the puzzle
  happens). A room can be good from the door and useless from the middle.
- Use a wide-ish FOV (90–100) to approximate what the player sees.
- **An editor render cannot answer §7 at all.** TrenchBroom draws the world essentially
  fullbright; `light` entities are unbaked point entities. Everything about layers,
  contrast, pools of light and colour temperature needs a compiled/in-game render. From the
  editor you can judge form, scale, proportion, ordering, route, construction, material and
  craft — that is most of this list — but write "unjudged" against the light section rather
  than guessing, and come back to it once the map is compiled.

---

## When to run this

**Every time you make a substantial change.** This is not a final polish pass - it is the
step that finds the defects. Screenshot every area you touched, at eye height, and work
through the list before calling the work done. The geometry checks and the reviewer's eye
find disjoint sets of problems, and the ones only visible here are the ones that make a
level feel wrong rather than break it.

**Run the structural check as well, not instead.** `query.leaks` must come back sealed and
`nav.reachable` from the player start must come back with `unreachable: []`. This document
cannot find a severed level: every room can photograph beautifully while the level is four
disconnected islands, because the camera walks through walls and the player does not. The
two checks are a pair.

---

## 0. The three-second test

Before analysing anything. Answer fast, on instinct, and write the answers down before you
start rationalising.

1. **What is this place for?** If you can't say in four words, the space isn't
   communicating its function.
2. **Where do I go next?** If nothing in frame answers that, the space has no legibility
   and the player will wander.
3. **Would I recognise this room if I came back to it?** If not, it has no identity, and in
   a level where the player backtracks that is a real navigation failure, not a cosmetic
   one.

If all three fail, stop reading and fix those. Nothing further matters yet.

---

## 1. Is it a space, or is it a place?

> *"A space is physical, it has dimensions... A place is somewhere that activities, events
> and occasions happen."*

> *"Impressionable places are strongly remembered; they have significant characteristics,
> sounds, textures, events that make them memorable."*

- What **event** does this room exist to host? Can I see the room anticipating it — room to
  fight, cover to use, a thing to operate?
- Is the room an **arena for that event**, or just an enclosure the event happens to occur
  inside?
- What is the one **significant characteristic** someone would use to name this room —
  "the grinder room", "the one with the hooks"? Is that characteristic actually visible in
  this shot?
- Would the player describe this room by its function, its landmark, or not at all?
- Does anything here suggest **events that already happened** — blood, damage, an
  overturned thing, an abandoned task? A meat plant mid-catastrophe should read as a place
  with a past.

---

## 2. Scale and the human figure

> *"When something is scaled to fit or work easily with the human body, it can be said to
> be of human scale... Large spaces induce a sense of awe... but taken to extremes this
> mismatch of scale could leave us feeling exposed and vulnerable."*

- **Is there anything in frame at known human size** to calibrate against — a doorway, a
  railing, a step, a locker, a corpse? A big empty volume with no human-sized reference
  reads as *sizeless*, not as large. This is the single most common reason a big room
  looks like a box.
- Does the **ceiling** read the way I intended: pressing / ordinary / lofty / monumental?
  Check it against what the space is for. Awe is a choice; so is claustrophobia.
- If a 72-unit figure stood at the far wall, would they look **the right size**? Too small
  means the room is oversized for its purpose.
- Is the **doorway** unmistakably a doorway — not a hatch, not a hole, not a missing wall?
- **Ergonomics is effort, not just fit.** Is the route through here comfortable, or does
  it ask the player to thread a gap? Remember a gap between two waist-high things reads far
  more generous than the same gap between two full walls.
- **Proxemics:** at what distance will the player first meet whatever lives here?
  Intimate/personal distance = shock. Social/public distance = a problem to solve. Which
  one did I build, and is it the one I wanted?

---

## 3. Proportion — the anti-box audit

> *Proportion is judged against the shorter side.*

- Do **any two of width, depth and height look equal**? Equal reads as box. (You have
  `design.critique` for the numbers; here you are checking whether the eye agrees.)
- Does the **plan shape declare itself** in this view? An L, a chamfered octagon or a
  cross is only worth building if you can *see* it from inside. If the shot looks
  rectangular, the shaping is being wasted — the angle needs to be in view, or lit, or have
  something placed against it.
- Do the divisions on the surfaces — panel lines, trim bands, bay spacing — relate to the
  room's size, or are they arbitrary?
- **Manufactured sizes:** does anything visibly fail to land on the material module — a
  band showing 60% of a texture, a panel cut mid-pattern? That is the tell of dimensions
  chosen without reference to the material.

---

## 4. Ordering — does it look designed or accumulated?

Six devices; ask for each whether it is present, and whether it is doing something.

- **Axis** — is there a line the composition organises around? Do the openings sit on it,
  or are they scattered?
- **Datum** — is there a *continuous element at a constant height* tying the view together:
  a pipe run, a trim band, a conveyor rail, a catwalk, a light line? A long industrial space
  without a datum falls apart into unrelated walls.
- **Rhythm** — is there repetition, and is it at **two scales**? A "bass drum" of structural
  bays or columns, and a "hi-hat" of smaller repeats (fixtures, brackets, panel joints).
  One rhythm alone reads as monotony; two read as a building.
- **Emphasis / focal point** — is there one thing the eye goes to? *Is it the thing I want
  the player to walk toward?* If the brightest, reddest or most contrasting object is not
  the objective, the room is lying about where to go.
- **Balance** — is the composition stable but not static? Symmetrical, radial or
  asymmetrical is all fine; *accidentally lopsided* is not. A large plain area can balance
  a small intense one.
- **Unity / variety** — is one property shared across the view (material family, colour
  temperature, shape language) while others vary? Uniformity is not unity. Nothing shared
  at all is chaos.

---

## 5. Route and legibility

> *Enfilade: a suite of rooms whose doorways align so the eye threads from end to end.*

- Can I **see the exit** from here, or at least evidence of it — light spilling, a
  corridor mouth, a sign?
- Is there a **vista** — do I see *into* another space? A view that ends on a wall four
  metres away makes any level feel small.
- Is the **threshold marked**? A raised step, a change of material, a frame, a canopy, a
  light over it. *"A hole in a wall is not a doorway."*
- Does the view **reward walking toward it**? If the interesting thing is behind me, the
  composition is pointing the wrong way.
- Is there any **false affordance** — something that looks like a way through and isn't, or
  a walkable-looking surface that isn't reachable? Those cost the player trust.

---

## 6. Construction honesty

> *Four elements: structure, foundations, roof, walls and openings.*

- Does **everything visible have something holding it up**? Catwalks on posts or hangers,
  beams landing on columns or walls, machines standing on the floor.
- Do **openings show wall thickness**? A zero-depth doorway reads as cardboard. Is the
  reveal textured as the wall it was cut through, rather than as a default material?
- Does the structure read as a **system** — a frame you could describe — or as a set of
  unrelated objects? An industrial building is a frame; if I can't perceive the frame, it
  isn't reading as industrial.
- Is anything **passing through** anything else? A column through a deck, a beam through a
  wall, a pipe through a floor with no penetration detail. (`query.validate` and the
  `collide` policy catch most of these before you get here — but a screenshot catches the
  ones the geometry allows and the eye rejects.)
- Would this assembly **stand up**? Not literally — but if the answer is obviously no, the
  space stops being believable.

---

## 7. Light — the single biggest lever

> *"It is not necessary to flood a space with an even wash of light; in fact this will lead
> to bland and uninspiring schemes that are dispiriting. Conversely, the contrast of light
> and shade is stimulating."*

- Is this an **even wash**? If the histogram of the image would be one lump, the lighting
  has done no work. This is the default failure state of a first pass.
- Can I identify the **layers**: general/ambient, accent on a feature, task light where
  something must be done, decorative, kinetic (flicker/fire)? Which are missing?
- Is the **dark deliberate** — dark *against* something lit — or just unlit? Darkness only
  reads as darkness when there is light nearby to measure it by.
- Is the **brightest point** the place I want the player to go? Light is the cheapest
  signpost there is.
- Do the lights have **visible sources**? A pool of light with no fixture reads as a bug.
- Is anything important **hidden in shadow** that the player needs to find? Atmosphere must
  not cost legibility — a survival-horror level is dark *and* readable, not dark instead of
  readable.
- Does the **colour temperature** vary meaningfully — cold for dead/abandoned, warm for
  working/safe, red for alarm? Uniform temperature flattens the whole level.

---

## 8. Colour — what it does to the space

> *Warm and dark tones **advance** (close in, make smaller); cool and light tones
> **recede** (retreat, make larger).*

- **How many hues are in this image?** Neutral schemes are fine and often right here — but
  *"schemes using neutral colours can be calming and less vibrant, but need variety of
  texture and contrast to avoid becoming bland."* If it's all grey, is there enough
  **textural** variety to carry it?
- Is there an **accent**? *"Accent colours (small amounts of contrasting colour) can lift
  an otherwise ordinary scheme and transform it into something special."* One red alarm
  lamp, one yellow hazard stripe, one green EXIT — a very small area of saturated colour in
  a neutral field does enormous work.
- Are the colours doing the **right spatial job**?
  - A long corridor-like space feels less like a tunnel with an **advancing** (warm/dark)
    colour on the **short end walls**.
  - A low space feels taller with **receding** (cool/light) colours.
  - A too-tall space can be brought down with **advancing** colour on the ceiling and upper
    walls.
  - Receding colours + low contrast = spacious. Strong contrast or advancing colour =
    enclosed. Which did I want here?
- Do **shared colours link** this space to its neighbours (unity across the level), or does
  every room look like a different building?
- Is the colour I'm seeing the colour I chose, or is the **light tinting it**? Warm light on
  a neutral wall reads warm. Judge the pair, not the texture.

---

## 9. Material

> *"A diverse but harmonious selection of materials that beautifully express their natural
> features provide a richness to the scheme that in some cases obviates the need for
> superfluous decoration."*

- **How many materials are in frame?** Two or three doing distinct jobs is usually right.
  One is monotony; six is noise.
- Does each material **do a different job** — floor vs wall vs structure vs machine — or
  are they interchangeable?
- Are they **honest**? Metal reading as metal (modernity, strength, hard edge), concrete as
  concrete (mass, utility), grating as something you can see through. A material pretending
  to be another is worse than a plain one.
- Is there **discord worth having**? *"Any discord between our expectations of a material
  and the reality that we come across peaks our interest."* Tile in a slaughterhouse is
  exactly this — clinical hygiene against butchery.
- Do the materials **support the concept**? For this level: clinical tile, wet concrete,
  rusted steel, grating. Anything domestic or decorative is fighting the brief.
- Is there **wear where wear would happen** — grime at floor level, rust at joints and
  water, blood where the work was done, clean patches where things were moved? Uniform
  distress is as fake as no distress.

---

## 10. Surface craft

The small things that make it look built rather than generated.

- Is the **texture scale consistent** between adjacent surfaces? A wall at half the scale
  of its neighbour breaks the illusion instantly.
- Any visible **tiling artifact** — an obvious repeat, a landmark blemish appearing on a
  grid?
- Is a **prop wearing a wall texture at wall scale**? A 96x128 panel material on a 52-unit
  table is noise, and reads as untextured geometry. Props usually need `uv: "fit"`.
- Is any texture **used on an axis it doesn't tile on**? (The catalogue records this per
  texture; the screenshot is where you find out you ignored it.)
- Do **trims and bands land on real edges** — floor line, ceiling line, an opening — rather
  than floating mid-wall?
- Is anything **stretched**, mirrored oddly, or showing an arbitrary slice of its texture
  because the surface height doesn't match the material's?
- Are the **cut faces** of carved openings textured as the wall, not as a default?

---

## 11. Gameplay reading (our context, not the books')

The books stop here; the level does not.

- **Where would I fight from?** Is there cover, high ground, a choke, a retreat? A pretty
  room with no combat geometry is a corridor with decoration.
- Can I **read the walkable floor** from this view — is it obvious where I can go?
- Is there a **false floor** problem: grating, a pit edge, a dark drop that reads as solid?
- Are **affordances legible**: does the ladder look climbable, the breakable look
  breakable, the door look openable, the button look pressable?
- **Where is the ambush?** Can I see the place a threat will come from, at least in
  hindsight? Horror needs surprise to feel *fair* in retrospect.
- **Silhouette test:** if I dropped the brightness hard, would the space still be readable
  by its shapes alone? Survival horror is played in the dark.
- Does the space **support the pacing beat** it's assigned — tense corridor, open fight,
  quiet breather, set piece?

---

## 12. Two cheap whole-image tests

- **Squint.** Blur the image mentally. Does it collapse into a readable arrangement of
  light and dark masses with a clear focus? If it collapses into one uniform mush, the
  problem is contrast, not detail.
- **Greyscale.** If you removed colour, would it still read? If yes, the forms and lighting
  are doing the work and colour is a bonus. If it falls apart, colour is propping up weak
  composition.

---

## Red flags — any one of these means fix before moving on

| Seen in the shot | What it means |
|---|---|
| Even flat light everywhere | No lighting design has happened yet |
| All one grey, no texture variety | Bland neutral scheme; needs texture contrast or an accent |
| No human-sized object in a big room | The space reads sizeless, not large |
| Nothing to look at / no focal point | The player has no reason to move and no way to orient |
| Can't see any exit or hint of one | Legibility failure; expect wandering |
| Zero-depth openings | Reads as cardboard |
| Something floating with no support | Breaks belief immediately |
| A repeated element at exactly one spacing, nothing else | Monotony — needs a second rhythm |
| Two textures at obviously different scales meeting | Craft failure, reads as unfinished |
| A default/missing material anywhere | Always a bug |
| A prop that reads as a shimmering blank slab | Wall-scale texture on prop-scale geometry; fit the UVs |
| A band or prop crossing a doorway | Trim without `skip_openings`, or a prop placed without `query.clearance` |
| A thin sliver of trim standing in an opening | A carve that cut only the wall thickness; recut with `build.doorway`'s `clear` |
| The brightest thing is not the thing to walk toward | The room is lying about the route |
| Wall pattern too fine to measure the room against | A detail texture used as a wall - check its pixel size in `query.materials`; a wall wants 128px or more |
| A rack or cabinet you have to hunt for against its wall | No tonal contrast between prop and wall; swap one of them light-for-dark |
| A rack or stack standing neatly beside a door | Very likely blocking it - looks right, severs the level. Confirm with `nav.reachable`, not by eye |
| Nothing in the room but the room | No function-specific props; the space has no purpose (§8 of SKILL.md) |
| A hard-edged black wedge across a floor | Two triangulated floor prisms z-fighting; relay that floor as abutting cuboids |

---

## From finding to fix

| Finding | Reach for |
|---|---|
| Reads as a box | `build.room` with a `footprint`; change a ceiling height; step the floor |
| No rhythm / no frame | `design.bays` |
| No focal point / dead view | `query.sightlines` to find the long view, then put something at the end of it |
| Can't tell where to go | Light the objective; mark the threshold |
| Flat lighting | Layer it: ambient + accent + task + kinetic; kill some lights to create contrast |
| Bland grey | One accent colour at small area; more textural variety; vary colour temperature |
| Floating / intersecting geometry | `collide: "trim"`, `query.clearance`, `query.validate` |
| Untextured reveals | Recarve (they now inherit the wall) or retexture the faces |
| Unsure the space is even usable | `nav.path` / `nav.reachable` — but that is a different question from this whole document |
| Blank grey props / prefabs | Unresolved material names; sweep the saved `.map` for names without the mod prefix |
| A room you cannot get into | `nav.path` into it, read `closest_approach`, then `query.clearance` on the volume in front of the opening |

---

## The honest caveat

This list is a way of *interrogating* an image, not a score. Every question has a
legitimate "no, and that's deliberate": a sealed dead-end should have no visible exit, a
freezer should be monochrome and cold, an airlock should be tight and featureless. The
value is in noticing that you made a choice, rather than discovering later that the engine
made it for you.

And Le Corbusier's rule applies to this document as much as to the Modulor:
*if it doesn't work, don't use it.*
