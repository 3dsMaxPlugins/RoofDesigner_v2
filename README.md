# Admonte Roof Designer

A 3ds Max 2027 modifier that covers a roof with tiles, ridge caps or any other
object. Pick an object, select edges or polygons of the roof, and the modifier
places copies along the edges or over the polygons.

![Rendered roof](sample_image/sample_image.jpg)
*Render: ridge caps placed along the ridge edges, tiles placed over the roof polygons.*

![Roof in the viewport](sample_image/viewport_display.png)
*The same scene in the viewport, with Viewport Dummy Boxes on: each copy is shown as a box the size of the object.*

## Features

**Edge level** – distribute an object along edges (ridges, hips, eaves).

- Spacing and Count. Count 0 fits as many copies as the edge allows; a fixed
  count is centred on the edge and can run past its ends.
- Auto Spacing from Size: the spacing is the object's length along the edge,
  so copies sit end to end. Overlap % makes neighbours overlap (as ridge caps
  do); a negative value leaves gaps.
- Rotation and Offset in edge space (along / side / up).
- Cut & Cap at Edge Ends: copies that run past the edge are cut and the holes
  are closed.

**Polygon level** – fill polygons with a grid of copies (roof tiles).

- Spacing X (along a row) and Spacing Y (between rows).
- Auto Spacing from Size: Spacing X and Y are the object's width and length,
  so copies sit edge to edge and fill the polygon. Overlap X % and Overlap Y %
  make neighbours and rows overlap (as roof tiles do); negative values leave
  gaps.
- Row Stagger %: shifts every other row, for a brick or tile pattern.
- Rows run horizontally and go up the slope, starting at the eave. Copies face
  along the polygon normal. Flat polygons use their longest side as the row
  direction.
- Rotation and Offset in polygon space (row / slope / up).
- Cut & Cap at Border: copies that cross the polygon border are cut and the
  holes are closed.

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
- Viewport Dummy Boxes: shows copies as boxes the size of the object to keep
  the viewport fast. Renders always use the real objects.

## Installing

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

- Settings are stored per edge and polygon number. Changing the roof's
  topology below the modifier can move them to other edges or polygons.
- Copies become part of the roof mesh and take the roof's material.
- Edge cuts are square, not mitred.
- On concave (e.g. L-shaped) polygons, a copy cut at an inside corner gets a
  bent cap.
- "Up the slope" uses the roof object's own Z axis.
- The picked object's own scale and rotation are not applied to the copies;
  only its pivot offset is.
- Interactive renderers (ActiveShade, IPR) may show the dummy boxes.
