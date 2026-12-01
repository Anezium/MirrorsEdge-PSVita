# Pawn movement

## Blocking contacts

Test every candidate triangle before updating the earliest blocking hit in either
collision format. This follows the per-hit filtering in retail MoveActor.
The pawn uses an axis-aligned box. For each outward plane normal n, triangle
anchor a and box extent e, clearance in Unreal units (uu) is
`c = dot(n, start - a) - dot(abs(n), e)`. Positive clearance is outside.
The change over one sweep is `s = dot(n, delta)`. Use the requested delta for
both the time of impact and the hit position. Subtracting two rounded world
positions can change the direction of a slide.

Clip the segment against the grown triangle's face, edge and axis planes.
A horizontal projection of the face normal adds a side bound for a tilted
wall that ends partway up the box. A candidate blocks only if all its planes
are inside their limits during a common interval in the move.

* At a start contact allow up to 1/256 uu of additional inward displacement,
  capped at 1/16 uu total depth. A floor the pawn rides leaves later walls
  eligible. A step-up clearance query uses the full 1/16 uu allowance.
* For an entry, report first touch of the limiting plane, before the allowance
  is consumed. Prefer the actual triangle face when entering it near its
  surface so a shared triangulation edge does not become an internal wall.
* For existing overlap beyond 1/16 uu, allow escape along the nearest normal.
  Beyond 1/8 uu also allow tangential motion within 1/256 uu. A blocked start
  between 1/32 and 1/8 uu deep can recover up to 1/8 uu by a swept correction.

## Slide and step

A move has four sweep iterations. Advance to contact, scale the displacement
by the unused fraction of the move, project it, then sweep it again. A hit
within the first 0.0001 of the move counts as touching. Its iteration number
does not determine whether it is a corner.

A single plane removes the inward component of the remainder. Walking uses
the latest walkable support plane, initially horizontal. Against a wall, keep
the component along the cross product of support and wall normals. A second
slope can constrain the move along the crease with the previous slope. Falling
uses a single plane in 3D, then a crease for two independent planes. Preserve
the vertical component of the crease. A previous plane rejects a candidate
pointing inward by more than 0.0001 times its length.

A corner stop requires a projected slide that enters another independent
constraint, or a remainder with no positive component along the request.
A flat corner can retry at MaxStepHeight. Sweep the raise, the raised move
and the drop. Accept the raised slide only if it lands on a higher, nearly
flat walkable surface. The live pawn measures blocked speed from swept
displacement. The paced route integrator uses its stored position difference.

## Host checks

Build and run `amr_movement_fuzz`. Set `AMR_FUZZ_SEED` to replay a seed and
`AMR_FUZZ_ONLY=kind:index` to print its ticks. Each of 11 scene types runs at
four origins up to 150,000 uu with a 1/64 uu vertex grid. The tests allow
1/8 uu overlap or ground error, a per-tick rise of MaxStepHeight + 5/8 uu,
and at most 0.05 uu backward motion on a free slide. Three consecutive ticks
below half the initial free slide step count as a pin.

Translated trajectories must stay within 0.5 uu + 1/32 uu per simulated tick
over the run. Every translated copy counts, including starts at stair and wall
ends. ALC1 and ALC3 must agree bit-for-bit on position and velocity and exactly
on physics and floor state. Float position storage can still change which tick
a pawn clears an edge. The Redesign report records the outstanding cases.
