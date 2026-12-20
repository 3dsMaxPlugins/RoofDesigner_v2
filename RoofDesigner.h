#pragma once

//**************************************************************************/
// DESCRIPTION: Common includes and declarations for the RoofDesigner plugin
//**************************************************************************/

#include "3dsmaxsdk_preinclude.h"
#include "resource.h"
#include <max.h>
#include <istdplug.h>
#include <iparamb2.h>
#include <iparamm2.h>
#include <maxtypes.h>
#include <mnmesh.h>
#include <polyobj.h>
#include <objmode.h>

extern TCHAR* GetString(int id);
extern HINSTANCE hInstance;

// Parameter block IDs
enum { roofdesigner_params };

// Parameter map (rollout) IDs within the block.
// map_main is always shown; map_edge / map_poly only at their sub-object level.
enum { map_main, map_edge, map_poly };

// Parameter IDs (add new parameters to the end to keep saved files loadable).
// To show a parameter in a level rollout, give it   p_ui, map_edge, ...   (or map_poly).
enum
{
	// Edge rollout: the "shared" settings being edited
	pb_edge_object,     // object distributed along the edge
	pb_edge_spacing,    // distance between copies
	pb_edge_rot_x,      // rotation of each copy around its pivot (edge space)
	pb_edge_rot_y,
	pb_edge_rot_z,
	pb_edge_offset_x,   // offset along the edge
	pb_edge_offset_y,   // offset sideways off the edge
	pb_edge_offset_z,   // offset up from the roof surface
	pb_edge_nodes,      // every object saved onto an edge (edges store an index into this)
	pb_edge_count,      // copies per edge, placed pb_edge_spacing apart; 0 = as many as fit
	pb_edge_trim,       // cut copies at the edge ends and cap the holes

	// Polygon rollout: the "shared" settings being edited.
	// Polygon space: X along a row (horizontal, parallel to the eave),
	// Y up the slope, Z = polygon normal.
	pb_poly_object,     // object distributed over the polygon
	pb_poly_spacing_x,  // distance between copies in a row
	pb_poly_spacing_y,  // distance between rows
	pb_poly_stagger,    // every other row is shifted by this % of pb_poly_spacing_x
	pb_poly_rot_x,      // rotation of each copy around its pivot (polygon space)
	pb_poly_rot_y,
	pb_poly_rot_z,
	pb_poly_offset_x,   // offset along the row
	pb_poly_offset_y,   // offset up the slope
	pb_poly_offset_z,   // offset up from the roof surface
	pb_poly_trim,       // cut copies at the polygon border and cap the holes
	pb_poly_nodes,      // every object saved onto a polygon (polygons store an index into this)

	// Display: show copies as boxes the size of the object in the viewport
	// (faster); renders always get the real objects
	pb_edge_proxy,      // for every edge copy
	pb_poly_proxy,      // for every polygon copy

	// Polygon rollout: automatic spacing
	pb_poly_auto_spacing, // spacing from the object's size (copies edge to edge)
	pb_poly_overlap_x,    // with auto spacing: overlap of neighbours in a row, % of the object's width
	pb_poly_overlap_y,    // with auto spacing: overlap of rows, % of the object's length

	// Edge rollout: automatic spacing
	pb_edge_auto_spacing, // spacing from the object's length along the edge (copies end to end)
	pb_edge_overlap,      // with auto spacing: overlap of neighbours, % of the object's length

	// Material ID given to the copies (1-based; 0 = keep the object's own IDs)
	pb_edge_mtl_id,
	pb_poly_mtl_id,
};
