# Admonte Roof Designer

A 3ds Max 2027 modifier that covers a roof with tiles, ridge caps or any other
object. Pick an object, select edges or polygons of the roof, and the modifier
places copies along the edges or over the polygons.

![Rendered roof](sample_image/sample_image.jpg)
*Render: ridge caps placed along the ridge edges, tiles placed over the roof polygons.*

![Cross-gable roof, front view](sample_image/sample_image_2.jpg)
*Front view of a cross-gable roof: tiles are cut and capped flush with the roof edges, and ridge caps run along both ridges.*

![Cross-gable roof, top view](sample_image/sample_image_3.jpg)
*Top view: on each roof polygon the rows stay level and run up the slope, and tiles are cut along the valleys where the two roofs meet.*

![Roof in the viewport](sample_image/viewport_display.png)
*A roof in the viewport with Viewport Dummy Boxes on: each copy is shown as a box the size of the object.*

## Features

**Edge level** – distribute an object along edges (ridges, hips, eaves).

- Spacing and Count. Count 0 fits as many copies as the edge allows; a fixed
  count is centred on the edge and can run past its ends.
- Auto Spacing from Size: the spacing is the object's length along the edge,
  so copies sit end to end. Overlap % makes neighbours overlap (as ridge caps
  do); a negative value leaves gaps.
- Rotation and Offset in edge space (along / side / up).
- Cut & Cap at Edge Ends: copies that run past the edge are cut and the holes
  are closed. Where two edges with copies meet (a hip meeting a ridge, a
  corner of an eave), the cut is mitred along the bisector, so the copies of
  the two edges meet without overlapping.

**Polygon level** – fill polygons with a grid of copies (roof tiles).

- Spacing X (along a row) and Spacing Y (between rows).
- Auto Spacing from Size: Spacing X and Y are the object's width and length,
  so copies sit edge to edge and fill the polygon. Overlap X % and Overlap Y %
  make neighbours and rows overlap (as roof tiles do); negative values leave
  gaps.
- Row Stagger %: shifts every other row, for a brick or tile pattern.
- Rows run horizontally and go up the slope, starting at the eave. Copies face
  along the polygon normal. Flat polygons use their longest side as the row
  direction. "Horizontal" and "up" are the world's, so a rotated roof object
  still gets level rows; the copies update when the roof (or its parent) is
  rotated.
- Rotation and Offset in polygon space (row / slope / up).
- Cut & Cap at Border: copies that cross the polygon border are cut and the
  holes are closed. On concave (e.g. L-shaped) polygons the caps at inside
  corners are split, so every cap is flat.

**Both levels**

- Shared Properties: *Save to Selected* stores the current settings on the
  selected edges or polygons; *Remove from Selected* clears them. Each edge or
  polygon can have its own object and settings. Saving and removing can be
  undone, and settings are kept in the .max file.
- While you work at a level, the selected edges or polygons preview the
  current panel values.
- Auto spacing measures the object as placed, with its Rotation applied: a
  tile rotated 90° swaps width and length. While it is on, the manual Spacing
  spinners are disabled.
- Material ID: gives the copies one material ID, so a Multi/Sub-Object
  material on the roof can give tiles and ridge caps their own materials.
  0 keeps the picked object's own IDs.
- The picked object's scale and rotation (as set on its node) are applied to
  the copies; a mirrored object keeps its normals facing out.
- Settings remember where their edge or polygon is. If edges or polygons are
  added or deleted below the modifier, the settings follow them to their new
  numbers.
- Viewport Dummy Boxes: shows copies as boxes the size of the object to keep
  the viewport fast. Renders and ActiveShade always use the real objects.

## Installing

Download the provided .zip file from this repository. 
OR:

1. Build the plugin (see below), or get a built `RoofDesigner.dlm`.
2. In 3ds Max, open **Customize > Configure System Paths > 3rd Party Plug-Ins**
   and add the folder containing `RoofDesigner.dlm` (and its `en-US` folder).
3. Restart 3ds Max. The modifier is listed as **Admonte Roof Designer**.

## Using it

1. Model the roof as one object, and the tile, ridge cap, etc. as separate
   objects. A copy sits on the roof by the object's pivot.
2. Add **Admonte Roof Designer** to the roof.
3. Go to the **Edge** or **Polygon** sub-object level.
4. Click **Pick Object** and pick the object to distribute.
5. Select edges or polygons and adjust the settings. The selection shows a
   preview. For tiles and ridge caps, turn on **Auto Spacing from Size** and
   set the overlap.
6. Click **Save to Selected Edges** / **Save to Selected Polygons** to keep the
   result after you leave the level.
7. To give tiles and ridge caps their own materials, assign a
   Multi/Sub-Object material to the roof and set a different **Material ID**
   for each level before saving.

## MAXScript

The modifier is `Admonte_Roof_Designer` (or `RoofDesigner`).

| Edge level | Polygon level |
|---|---|
| `edgeObject` | `polyObject` |
| `edgeSpacing`, `edgeCount` | `polySpacingX`, `polySpacingY`, `polyStagger` |
| `edgeAutoSpacing`, `edgeOverlap` | `polyAutoSpacing`, `polyOverlapX`, `polyOverlapY` |
| `edgeRotationX/Y/Z` | `polyRotationX/Y/Z` |
| `edgeOffsetX/Y/Z` | `polyOffsetX/Y/Z` |
| `edgeCutAndCap` | `polyCutAndCap` |
| `edgeMaterialID` | `polyMaterialID` |
| `edgeShowDummies` | `polyShowDummies` |

## Building

Requirements:

- 3ds Max 2027 SDK (environment variable `ADSK_3DSMAX_SDK_2027`)
- Visual Studio with the C++ desktop workload. The project uses the SDK's
  toolset (v143) when installed and falls back to a newer one.

```
MSBuild RoofDesigner.sln /p:Configuration=Release /p:Platform=x64
```

Output: `bin\x64\Release\RoofDesigner.dlm`. The **Hybrid** configuration is
for debugging. Close 3ds Max before rebuilding, because it locks the plugin
file.

## Limitations

- Settings find their edge or polygon by its position. If the topology below
  the modifier changes *and* that edge or polygon moves in the same edit, the
  settings stay on the old number.
- Copies are part of the roof mesh: they use the roof's material, chosen per
  copy through Material ID.
- Edge cuts are mitred only where edges with copies meet; at a vertex where
  three or more such edges meet, an edge is mitred against the one that
  continues it most directly.
- Interactive renderers that don't run through ActiveShade (e.g. a renderer's
  own IPR window) may still show the dummy boxes; turn the dummies off there.
