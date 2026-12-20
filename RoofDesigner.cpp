//**************************************************************************/
// DESCRIPTION: Admonte Roof Designer modifier.
//              Converts the input to Editable Poly and provides Edge and
//              Polygon sub-object selection. The selection is passed up the
//              stack.
//              Edge level: an object can be distributed along edges, with
//              spacing, rotation and offset saved per edge.
//              Polygon level: an object can be distributed over polygons in
//              a staggered grid, with settings saved per polygon.
//**************************************************************************/

#include "RoofDesigner.h"
#include <ISceneEventManager.h>
#include <modstack.h>
#include <notify.h>
#include <algorithm>
#include <map>
#include <set>
#include <vector>

#define RoofDesigner_CLASS_ID Class_ID(0x61f2c9cc, 0x18fdb2ed)

#define PBLOCK_REF 0

// Sub-object levels. 0 is always the object level.
enum SelLevel
{
	SEL_OBJECT = 0,
	SEL_EDGE   = 1,
	SEL_POLY   = 2,
};

// Lookup tables indexed by SelLevel
static const int   kMeshSelLevel[]  = { MNM_SL_OBJECT, MNM_SL_EDGE,     MNM_SL_FACE };
static const DWORD kLevelDispFlag[] = { 0,             MNDISP_SELEDGES, MNDISP_SELFACES };
static const int   kHitLevel[]      = { 0,             SUBHIT_MNEDGES,  SUBHIT_MNFACES };

// Save chunk IDs
#define SELLEVEL_CHUNK 0x0100
#define EDGESEL_CHUNK  0x0200
#define FACESEL_CHUNK  0x0210
#define EDGEPROPS_CHUNK    0x0300 // v1: no count (files saved before Count existed)
#define EDGEPROPS_V2_CHUNK 0x0310 // v2: adds count
#define EDGEPROPS_V3_CHUNK 0x0320 // v3: adds trim (cut and cap)
#define EDGEPROPS_V4_CHUNK 0x0330 // v4: adds auto spacing and overlap
#define EDGEPROPS_V5_CHUNK 0x0340 // v5: adds material ID and the edge's position
#define POLYPROPS_CHUNK    0x0400 // v1
#define POLYPROPS_V2_CHUNK 0x0410 // v2: adds auto spacing and overlap
#define POLYPROPS_V3_CHUNK 0x0420 // v3: adds material ID and the polygon's position

// Modifier stack icons (same ones Editable Poly uses)
static GenSubObjType SOT_Edge(_T("Edge"), _T("CommandPanel/Modify/ModifierStack/EdgeStack"), 0);
static GenSubObjType SOT_Poly(_T("Polygon"), _T("CommandPanel/Modify/ModifierStack/PloygonStack"), 0);

ClassDesc2* GetRoofDesignerDesc();

//=============================================================================
// Settings saved on one edge
//=============================================================================

struct EdgeProps
{
	int   node = -1;          // index into pb_edge_nodes, -1 = no object
	float spacing = 30.0f;
	int   count = 0;              // copies per edge; 0 = as many as fit at spacing
	int   trim = 0;               // 1 = cut copies at the edge ends and cap the holes
	float rot[3] = { 0, 0, 0 };    // radians
	float offset[3] = { 0, 0, 0 }; // edge space: along, side, up
	int   autoSpacing = 0;         // 1 = spacing from the object's length (spacing ignored)
	float overlap = 0.0f;          // with autoSpacing: % of the object's length
	int   mtlID = 0;               // material ID of the copies (1-based); 0 = the object's own IDs

	// Where the edge is (its two ends), so the settings can find their edge
	// again if the edge numbers change below the modifier
	int    hasSig = 0;
	Point3 sig[2] = { Point3(0, 0, 0), Point3(0, 0, 0) };
};

using EdgePropsMap = std::map<int, EdgeProps>; // edge index -> settings

//=============================================================================
// Settings saved on one polygon
//=============================================================================

struct PolyProps
{
	int   node = -1;                   // index into pb_poly_nodes, -1 = no object
	float spacing[2] = { 30.0f, 30.0f }; // X: in a row, Y: between rows
	float stagger = 0.0f;              // shift of every other row, % of spacing X
	int   trim = 0;                    // 1 = cut copies at the polygon border and cap the holes
	float rot[3] = { 0, 0, 0 };        // radians
	float offset[3] = { 0, 0, 0 };     // polygon space: row, slope, up
	int   autoSpacing = 0;             // 1 = spacing from the object's size (spacing[] ignored)
	float overlap[2] = { 0.0f, 0.0f }; // with autoSpacing: % of the object's width / length
	int   mtlID = 0;                   // material ID of the copies (1-based); 0 = the object's own IDs

	// Where the polygon is (its centre and number of sides), so the settings
	// can find their polygon again if the polygon numbers change below the modifier
	int    hasSig = 0;
	Point3 sigCenter = Point3(0, 0, 0);
	int    sigDeg = 0;
};

using PolyPropsMap = std::map<int, PolyProps>; // face index -> settings

//=============================================================================
// Finding saved settings' edges and polygons again after a topology change
//=============================================================================

namespace
{
	bool Near(const Point3& a, const Point3& b, float tol) { return LengthSquared(a - b) <= tol * tol; }

	void SetSignature(const MNMesh& m, int ei, EdgeProps& p)
	{
		p.sig[0] = m.v[m.e[ei].v1].p;
		p.sig[1] = m.v[m.e[ei].v2].p;
		p.hasSig = 1;
	}
	bool EdgeMatches(const MNMesh& m, int ei, const EdgeProps& p, float tol)
	{
		if (ei < 0 || ei >= m.nume || m.e[ei].GetFlag(MN_DEAD))
			return false;
		const Point3& a = m.v[m.e[ei].v1].p;
		const Point3& b = m.v[m.e[ei].v2].p;
		return (Near(a, p.sig[0], tol) && Near(b, p.sig[1], tol)) ||
		       (Near(a, p.sig[1], tol) && Near(b, p.sig[0], tol));
	}

	Point3 FaceCenter(const MNMesh& m, int fi)
	{
		const MNFace& f = m.f[fi];
		Point3 c(0, 0, 0);
		for (int k = 0; k < f.deg; ++k)
			c += m.v[f.vtx[k]].p;
		return f.deg > 0 ? c / static_cast<float>(f.deg) : c;
	}
	void SetSignature(const MNMesh& m, int fi, PolyProps& p)
	{
		p.sigCenter = FaceCenter(m, fi);
		p.sigDeg = m.f[fi].deg;
		p.hasSig = 1;
	}
	bool PolyMatches(const MNMesh& m, int fi, const PolyProps& p, float tol)
	{
		if (fi < 0 || fi >= m.numf || m.f[fi].GetFlag(MN_DEAD) || m.f[fi].deg != p.sigDeg)
			return false;
		return Near(FaceCenter(m, fi), p.sigCenter, tol);
	}

	// Moves each saved setting to the edge / polygon at its saved position if
	// its own number now points somewhere else (topology changed below the
	// modifier). Settings whose position is found nowhere keep their number
	// (e.g. the roof was reshaped without changing its topology). Positions
	// are then refreshed, so they follow later edits.
	template <class MapT, class MatchFn, class CountFn>
	void ResolveSaved(const MNMesh& m, MapT& props, float tol, MatchFn matches, CountFn count)
	{
		if (props.empty())
			return;
		MapT resolved;
		const int n = count(m);
		for (auto& kv : props)
		{
			int index = kv.first;
			auto p = kv.second;
			if (p.hasSig && !matches(m, index, p, tol))
			{
				for (int i = 0; i < n; ++i)
					if (matches(m, i, p, tol)) { index = i; break; }
			}
			if (index < n)
				SetSignature(m, index, p);
			resolved.emplace(index, p); // the first one wins if two land on the same place
		}
		props.swap(resolved);
	}
}

//=============================================================================
// Per-object data: the selection and per-edge settings for one object the
// modifier is applied to
//=============================================================================

class RoofDesignerData : public LocalModData
{
public:
	BitArray edgeSel;
	BitArray faceSel;
	EdgePropsMap edgeProps;
	PolyPropsMap polyProps;
	BOOL held = FALSE;
	Point3 lastUp = Point3(0, 0, 1); // world up in object space, as last used

	// Re-match saved settings to their edges / polygons (see ResolveSaved)
	void ResolveSaved(const MNMesh& m)
	{
		const float tol = std::max(1e-4f, 1e-5f * Length(const_cast<MNMesh&>(m).getBoundingBox().Width()));
		::ResolveSaved(m, edgeProps, tol,
			[](const MNMesh& mm, int i, const EdgeProps& p, float t) { return EdgeMatches(mm, i, p, t); },
			[](const MNMesh& mm) -> int { return mm.nume; });
		::ResolveSaved(m, polyProps, tol,
			[](const MNMesh& mm, int i, const PolyProps& p, float t) { return PolyMatches(mm, i, p, t); },
			[](const MNMesh& mm) -> int { return mm.numf; });
	}

	RoofDesignerData() = default;
	explicit RoofDesignerData(MNMesh& m)
	{
		m.getEdgeSel(edgeSel);
		m.getFaceSel(faceSel);
	}
	~RoofDesignerData() override { FreeCache(); }

	LocalModData* Clone() override
	{
		RoofDesignerData* d = new RoofDesignerData;
		d->edgeSel = edgeSel;
		d->faceSel = faceSel;
		d->edgeProps = edgeProps;
		d->polyProps = polyProps;
		d->lastUp = lastUp;
		return d;
	}

	// Cached copy of the input mesh, used for hit testing and display
	MNMesh* GetMesh() { return mesh; }
	void SetCache(const MNMesh& m)
	{
		if (mesh) *mesh = m;
		else mesh = new MNMesh(m);
		SyncSizes();
	}
	void FreeCache()
	{
		delete mesh;
		mesh = nullptr;
	}

	// Keep the bit arrays the same size as the mesh
	void SyncSizes()
	{
		if (!mesh) return;
		if (edgeSel.GetSize() != mesh->ENum()) edgeSel.SetSize(mesh->ENum(), TRUE);
		if (faceSel.GetSize() != mesh->FNum()) faceSel.SetSize(mesh->FNum(), TRUE);
	}

	BitArray& Sel(int level) { return (level == SEL_EDGE) ? edgeSel : faceSel; }

private:
	MNMesh* mesh = nullptr;
};

namespace
{
	class SourceMeshCache; // picked objects as meshes, converted once per evaluation
	class CopyCollector;   // the copies added in one evaluation
}

//=============================================================================
// Modifier
//=============================================================================

class RoofDesigner : public Modifier
{
public:
	RoofDesigner();
	~RoofDesigner() override;

	void DeleteThis() override { delete this; }

	// From Animatable
	const TCHAR* GetObjectName(bool localized) const override { return localized ? GetString(IDS_CLASS_NAME) : _T("Admonte Roof Designer"); }
	Class_ID ClassID() override { return RoofDesigner_CLASS_ID; }
	SClass_ID SuperClassID() override { return OSM_CLASS_ID; }
	void GetClassName(MSTR& s, bool localized) const override { s = localized ? GetString(IDS_CLASS_NAME) : _T("Admonte Roof Designer"); }

	int NumSubs() override { return 1; }
	Animatable* SubAnim(int /*i*/) override { return pblock; }
	MSTR SubAnimName(int /*i*/, bool localized) override { return localized ? GetString(IDS_PARAMS) : _T("Parameters"); }

	int NumParamBlocks() override { return 1; }
	IParamBlock2* GetParamBlock(int /*i*/) override { return pblock; }
	IParamBlock2* GetParamBlockByID(BlockID id) override { return (pblock && pblock->ID() == id) ? pblock : nullptr; }

	// From Modifier
	// Distributed copies are added to the mesh, so every topology-dependent channel is involved.
	ChannelMask ChannelsUsed() override { return GEOM_CHANNEL | TOPO_CHANNEL | TEXMAP_CHANNEL | VERTCOLOR_CHANNEL; }
	// PolyObjects have no separate selection channel: edge/face selection lives in TOPO_CHANNEL
	ChannelMask ChannelsChanged() override { return SELECT_CHANNEL | SUBSEL_TYPE_CHANNEL | GEOM_CHANNEL | TOPO_CHANNEL | TEXMAP_CHANNEL | VERTCOLOR_CHANNEL; }
	Class_ID InputType() override { return polyObjectClassID; }
	void ModifyObject(TimeValue t, ModContext& mc, ObjectState* os, INode* node) override;
	void NotifyInputChanged(const Interval& changeInt, PartID partID, RefMessage message, ModContext* mc) override;
	Interval LocalValidity(TimeValue t) override;
	BOOL DependOnTopology(ModContext& /*mc*/) override { return TRUE; }

	// Dummy boxes are for the viewport only: renders get the real objects
	int RenderBegin(TimeValue t, ULONG flags) override;
	int RenderEnd(TimeValue t) override;

	// From BaseObject
	BOOL ChangeTopology() override { return TRUE; } // adds distributed copies
	CreateMouseCallBack* GetCreateMouseCallBack() override { return nullptr; }
	void BeginEditParams(IObjParam* ip, ULONG flags, Animatable* prev) override;
	void EndEditParams(IObjParam* ip, ULONG flags, Animatable* next) override;

	// Sub-object selection
	int NumSubObjTypes() override { return 2; }
	ISubObjType* GetSubObjType(int i) override;
	void ActivateSubobjSel(int level, XFormModes& modes) override;
	int HitTest(TimeValue t, INode* inode, int type, int crossing, int flags, IPoint2* p, ViewExp* vpt, ModContext* mc) override;
	void SelectSubComponent(HitRecord* hitRec, BOOL selected, BOOL all, BOOL invert = FALSE) override;
	void ClearSelection(int selLevel) override;
	void SelectAll(int selLevel) override;
	void InvertSelection(int selLevel) override;
	int Display(TimeValue t, INode* inode, ViewExp* vpt, int flags, ModContext* mc) override;
	void GetWorldBoundBox(TimeValue t, INode* inode, ViewExp* vpt, Box3& box, ModContext* mc) override;
	void GetSubObjectCenters(SubObjAxisCallback* cb, TimeValue t, INode* node, ModContext* mc) override;
	void GetSubObjectTMs(SubObjAxisCallback* cb, TimeValue t, INode* node, ModContext* mc) override;

	// From ReferenceMaker / ReferenceTarget
	int NumRefs() override { return 1; }
	RefTargetHandle GetReference(int i) override { return (i == PBLOCK_REF) ? pblock : nullptr; }
	RefTargetHandle Clone(RemapDir& remap) override;
	RefResult NotifyRefChanged(const Interval& changeInt, RefTargetHandle hTarget, PartID& partID, RefMessage message, BOOL propagate) override;

	// Loading/Saving
	IOResult Load(ILoad* iload) override;
	IOResult Save(ISave* isave) override;
	IOResult LoadLocalData(ILoad* iload, LocalModData** pld) override;
	IOResult SaveLocalData(ISave* isave, LocalModData* ld) override;

	// Called whenever the selection changes
	void LocalDataChanged();

	// Edge rollout actions
	void SaveToSelectedEdges();
	void RemoveFromSelectedEdges();

	// Polygon rollout actions
	void SaveToSelectedPolys();
	void RemoveFromSelectedPolys();

	// "N selected (M saved), K saved" line of the current level's rollout
	void UpdateLevelStatus();

	// True if dummies are on for edge or polygon copies
	bool AnyDummies();
	// Re-evaluate the copies (e.g. after switching between viewport and render)
	void NotifyCopiesChanged();

	// Every RoofDesigner that exists, for the scene-wide callbacks
	static std::set<RoofDesigner*>& Instances();
	// An interactive renderer (ActiveShade) is running: dummies show the real objects
	static bool interactiveRendering;

	int selLevel = SEL_OBJECT;

protected:
	void SetReference(int i, RefTargetHandle rtarg) override
	{
		if (i == PBLOCK_REF)
			pblock = static_cast<IParamBlock2*>(rtarg);
	}

private:
	bool SelectionCenter(ModContext* mc, Point3& center);
	void UpdateLevelRollout();
	void UpdateLevelControls(); // enable the spinners that apply (manual vs. auto spacing)
	void DestroyLevelRollout();

	// Objects saved onto edges / polygons are kept in a node table
	// (pb_edge_nodes / pb_poly_nodes); edges and polygons store an index.
	INode* SavedNode(ParamID tab, int index);
	int SavedNodeIndex(ParamID tab, INode* node); // adds the node if needed

	// Edge distribution helpers
	EdgeProps PanelProps(TimeValue t);
	void LoadSelectedEdgeSettings();
	void DistributeAlongEdges(TimeValue t, MNMesh& mesh, RoofDesignerData* d, const Point3& up, SourceMeshCache& sources, CopyCollector& out);
	bool PropsForEdge(int ei, RoofDesignerData* d, bool preview, const EdgeProps& panel, INode* panelNode,
		const EdgeProps*& props, INode*& node);

	// Polygon distribution helpers
	PolyProps PolyPanelProps(TimeValue t);
	void LoadSelectedPolySettings();
	void DistributeOverPolygons(TimeValue t, MNMesh& mesh, RoofDesignerData* d, const Point3& up, SourceMeshCache& sources, CopyCollector& out);
	bool PropsForPoly(int fi, RoofDesignerData* d, bool preview, const PolyProps& panel, INode* panelNode,
		const PolyProps*& props, INode*& node);

	Interval NodesValidity(TimeValue t);

	// Real objects instead of dummies (rendering, or an interactive renderer running)
	bool ShowRealObjects() const { return rendering || interactiveRendering; }

	IParamBlock2* pblock = nullptr; // Ref 0
	bool rendering = false;         // between RenderBegin and RenderEnd

	// Valid only while the modifier is open in the Modify panel
	static IObjParam* ip;
	static RoofDesigner* editMod;
	static SelectModBoxCMode* selectMode;
	static IParamMap2* levelMap;     // Edge or Polygon rollout currently shown
	static int levelMapLevel;        // SelLevel that levelMap belongs to
};

IObjParam* RoofDesigner::ip = nullptr;
bool RoofDesigner::interactiveRendering = false;
RoofDesigner* RoofDesigner::editMod = nullptr;
SelectModBoxCMode* RoofDesigner::selectMode = nullptr;
IParamMap2* RoofDesigner::levelMap = nullptr;
int RoofDesigner::levelMapLevel = SEL_OBJECT;

//=============================================================================
// Undo / redo of selection changes
//=============================================================================

class SelectRestore : public RestoreObj
{
public:
	SelectRestore(RoofDesigner* m, RoofDesignerData* data, int lvl)
		: mod(m), d(data), level(lvl)
	{
		d->held = TRUE;
		usel = d->Sel(level);
	}

	void Restore(int isUndo) override
	{
		if (isUndo) rsel = d->Sel(level);
		d->Sel(level) = usel;
		mod->LocalDataChanged();
	}
	void Redo() override
	{
		d->Sel(level) = rsel;
		mod->LocalDataChanged();
	}
	void EndHold() override { d->held = FALSE; }
	int Size() override { return sizeof(*this); }
	MSTR Description() override { return MSTR(_T("Roof Designer selection")); }

private:
	RoofDesigner* mod;
	RoofDesignerData* d;
	int level;
	BitArray usel, rsel;
};

// Undo / redo of saving or removing per-edge or per-polygon settings
template <class MapT, MapT RoofDesignerData::*Member>
class PropsRestore : public RestoreObj
{
public:
	PropsRestore(RoofDesigner* m, RoofDesignerData* data)
		: mod(m), d(data), before(data->*Member) {}

	void Restore(int isUndo) override
	{
		if (isUndo) after = d->*Member;
		d->*Member = before;
		Changed();
	}
	void Redo() override
	{
		d->*Member = after;
		Changed();
	}
	int Size() override { return sizeof(*this); }
	MSTR Description() override { return MSTR(_T("Roof Designer properties")); }

private:
	void Changed()
	{
		mod->NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
		mod->UpdateLevelStatus();
	}

	RoofDesigner* mod;
	RoofDesignerData* d;
	MapT before, after;
};

using EdgePropsRestore = PropsRestore<EdgePropsMap, &RoofDesignerData::edgeProps>;
using PolyPropsRestore = PropsRestore<PolyPropsMap, &RoofDesignerData::polyProps>;

//=============================================================================
// Class descriptor
//=============================================================================

class RoofDesignerClassDesc : public ClassDesc2
{
public:
	int          IsPublic() override                       { return TRUE; }
	void*        Create(BOOL /*loading*/ = FALSE) override { return new RoofDesigner(); }
	const TCHAR* ClassName() override                      { return GetString(IDS_CLASS_NAME); }
	const TCHAR* NonLocalizedClassName() override          { return _T("Admonte Roof Designer"); }
	SClass_ID    SuperClassID() override                   { return OSM_CLASS_ID; }
	Class_ID     ClassID() override                        { return RoofDesigner_CLASS_ID; }
	const TCHAR* Category() override                       { return GetString(IDS_CATEGORY); }
	const TCHAR* InternalName() override                   { return _T("RoofDesigner"); } // MAXScript name
	HINSTANCE    HInstance() override                      { return hInstance; }
};

ClassDesc2* GetRoofDesignerDesc()
{
	static RoofDesignerClassDesc roofDesignerDesc;
	return &roofDesignerDesc;
}

//=============================================================================
// Parameter block
//=============================================================================

// Rejects picking an object that depends on this modifier (e.g. the roof
// itself), which would create a circular dependency.
class ObjectPickValidator : public PBValidator
{
public:
	BOOL Validate(PB2Value& /*v*/) override { return TRUE; }
	BOOL Validate(PB2Value& v, ReferenceMaker* owner, ParamID /*id*/, int /*tabIndex*/) override
	{
		INode* node = static_cast<INode*>(v.r);
		if (!node || !owner)
			return TRUE;
		IParamBlock2* pb = static_cast<RoofDesigner*>(owner)->GetParamBlock(0);
		return pb && node->TestForLoop(FOREVER, pb) == REF_SUCCEED;
	}
};
static ObjectPickValidator objectPickValidator;

// Handles the Edge and Polygon rollout buttons
class LevelDlgProc : public ParamMap2UserDlgProc
{
public:
	RoofDesigner* mod = nullptr;

	INT_PTR DlgProc(TimeValue /*t*/, IParamMap2* /*map*/, HWND /*hWnd*/, UINT msg, WPARAM wParam, LPARAM /*lParam*/) override
	{
		if (msg == WM_COMMAND && mod)
		{
			switch (LOWORD(wParam))
			{
			case IDC_EDGE_SAVE:   mod->SaveToSelectedEdges();     return TRUE;
			case IDC_EDGE_REMOVE: mod->RemoveFromSelectedEdges(); return TRUE;
			case IDC_POLY_SAVE:   mod->SaveToSelectedPolys();     return TRUE;
			case IDC_POLY_REMOVE: mod->RemoveFromSelectedPolys(); return TRUE;
			}
		}
		return FALSE;
	}
	void DeleteThis() override {}
};
static LevelDlgProc levelDlgProc;

// One parameter block, split over several rollouts (maps).
// Only map_main is created automatically; the Edge and Polygon rollouts are
// created and destroyed by UpdateLevelRollout() as the sub-object level changes.
static ParamBlockDesc2 roofdesigner_param_blk(
	roofdesigner_params, _T("params"), 0, GetRoofDesignerDesc(),
	P_AUTO_CONSTRUCT + P_AUTO_UI + P_MULTIMAP, PBLOCK_REF,
	// automatic rollouts
	1,
	map_main, IDD_PANEL, IDS_PARAMS, 0, 0, nullptr,

	// --- Edge rollout ---
	pb_edge_object, _T("edgeObject"), TYPE_INODE, 0, IDS_EDGE_OBJECT,
		p_ui, map_edge, TYPE_PICKNODEBUTTON, IDC_EDGE_PICK,
		p_sclassID, GEOMOBJECT_CLASS_ID,
		p_prompt, IDS_EDGE_PICK_PROMPT,
		p_validator, &objectPickValidator,
		p_end,
	pb_edge_spacing, _T("edgeSpacing"), TYPE_WORLD, 0, IDS_EDGE_SPACING,
		p_default, 30.0f,
		p_range, 0.01f, 1.0e6f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_EDGE_SPACING_EDIT, IDC_EDGE_SPACING_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_edge_rot_x, _T("edgeRotationX"), TYPE_ANGLE, 0, IDS_EDGE_ROT_X,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_EDGE_ROT_X_EDIT, IDC_EDGE_ROT_X_SPIN, 1.0f,
		p_end,
	pb_edge_rot_y, _T("edgeRotationY"), TYPE_ANGLE, 0, IDS_EDGE_ROT_Y,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_EDGE_ROT_Y_EDIT, IDC_EDGE_ROT_Y_SPIN, 1.0f,
		p_end,
	pb_edge_rot_z, _T("edgeRotationZ"), TYPE_ANGLE, 0, IDS_EDGE_ROT_Z,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_EDGE_ROT_Z_EDIT, IDC_EDGE_ROT_Z_SPIN, 1.0f,
		p_end,
	pb_edge_offset_x, _T("edgeOffsetX"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_X,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_EDGE_OFFSET_X_EDIT, IDC_EDGE_OFFSET_X_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_edge_offset_y, _T("edgeOffsetY"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_Y,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_EDGE_OFFSET_Y_EDIT, IDC_EDGE_OFFSET_Y_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_edge_offset_z, _T("edgeOffsetZ"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_Z,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_EDGE_OFFSET_Z_EDIT, IDC_EDGE_OFFSET_Z_SPIN, SPIN_AUTOSCALE,
		p_end,
	// Objects saved onto edges; no UI
	pb_edge_nodes, _T("edgeObjects"), TYPE_INODE_TAB, 0, 0, IDS_EDGE_NODES,
		p_end,
	pb_edge_count, _T("edgeCount"), TYPE_INT, 0, IDS_EDGE_COUNT,
		p_default, 0,
		p_range, 0, 10000,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_INT, IDC_EDGE_COUNT_EDIT, IDC_EDGE_COUNT_SPIN, 1.0f,
		p_end,
	pb_edge_trim, _T("edgeCutAndCap"), TYPE_BOOL, 0, IDS_EDGE_TRIM,
		p_default, FALSE,
		p_ui, map_edge, TYPE_CHECKBUTTON, IDC_EDGE_TRIM,
		p_end,

	// --- Polygon rollout ---
	pb_poly_object, _T("polyObject"), TYPE_INODE, 0, IDS_POLY_OBJECT,
		p_ui, map_poly, TYPE_PICKNODEBUTTON, IDC_POLY_PICK,
		p_sclassID, GEOMOBJECT_CLASS_ID,
		p_prompt, IDS_POLY_PICK_PROMPT,
		p_validator, &objectPickValidator,
		p_end,
	pb_poly_spacing_x, _T("polySpacingX"), TYPE_WORLD, 0, IDS_POLY_SPACING_X,
		p_default, 30.0f,
		p_range, 0.01f, 1.0e6f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_POLY_SPACING_X_EDIT, IDC_POLY_SPACING_X_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_poly_spacing_y, _T("polySpacingY"), TYPE_WORLD, 0, IDS_POLY_SPACING_Y,
		p_default, 30.0f,
		p_range, 0.01f, 1.0e6f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_POLY_SPACING_Y_EDIT, IDC_POLY_SPACING_Y_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_poly_stagger, _T("polyStagger"), TYPE_FLOAT, 0, IDS_POLY_STAGGER,
		p_default, 0.0f,
		p_range, 0.0f, 100.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_STAGGER_EDIT, IDC_POLY_STAGGER_SPIN, 1.0f,
		p_end,
	pb_poly_rot_x, _T("polyRotationX"), TYPE_ANGLE, 0, IDS_EDGE_ROT_X,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_ROT_X_EDIT, IDC_POLY_ROT_X_SPIN, 1.0f,
		p_end,
	pb_poly_rot_y, _T("polyRotationY"), TYPE_ANGLE, 0, IDS_EDGE_ROT_Y,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_ROT_Y_EDIT, IDC_POLY_ROT_Y_SPIN, 1.0f,
		p_end,
	pb_poly_rot_z, _T("polyRotationZ"), TYPE_ANGLE, 0, IDS_EDGE_ROT_Z,
		p_default, 0.0f,
		p_range, -360.0f, 360.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_ROT_Z_EDIT, IDC_POLY_ROT_Z_SPIN, 1.0f,
		p_end,
	pb_poly_offset_x, _T("polyOffsetX"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_X,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_POLY_OFFSET_X_EDIT, IDC_POLY_OFFSET_X_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_poly_offset_y, _T("polyOffsetY"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_Y,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_POLY_OFFSET_Y_EDIT, IDC_POLY_OFFSET_Y_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_poly_offset_z, _T("polyOffsetZ"), TYPE_WORLD, 0, IDS_EDGE_OFFSET_Z,
		p_default, 0.0f,
		p_range, -1.0e6f, 1.0e6f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_UNIVERSE, IDC_POLY_OFFSET_Z_EDIT, IDC_POLY_OFFSET_Z_SPIN, SPIN_AUTOSCALE,
		p_end,
	pb_poly_trim, _T("polyCutAndCap"), TYPE_BOOL, 0, IDS_POLY_TRIM,
		p_default, FALSE,
		p_ui, map_poly, TYPE_CHECKBUTTON, IDC_POLY_TRIM,
		p_end,
	// Objects saved onto polygons; no UI
	pb_poly_nodes, _T("polyObjects"), TYPE_INODE_TAB, 0, 0, IDS_POLY_NODES,
		p_end,

	// --- Display: copies as boxes the size of the object ---
	pb_edge_proxy, _T("edgeShowDummies"), TYPE_BOOL, 0, IDS_EDGE_PROXY,
		p_default, FALSE,
		p_ui, map_edge, TYPE_CHECKBUTTON, IDC_EDGE_PROXY,
		p_end,
	pb_poly_proxy, _T("polyShowDummies"), TYPE_BOOL, 0, IDS_POLY_PROXY,
		p_default, FALSE,
		p_ui, map_poly, TYPE_CHECKBUTTON, IDC_POLY_PROXY,
		p_end,

	// --- Polygon rollout: automatic spacing ---
	pb_poly_auto_spacing, _T("polyAutoSpacing"), TYPE_BOOL, 0, IDS_POLY_AUTO_SPACING,
		p_default, FALSE,
		p_ui, map_poly, TYPE_CHECKBUTTON, IDC_POLY_AUTO_SPACING,
		p_end,
	pb_poly_overlap_x, _T("polyOverlapX"), TYPE_FLOAT, 0, IDS_POLY_OVERLAP_X,
		p_default, 0.0f,
		p_range, -100.0f, 90.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_OVERLAP_X_EDIT, IDC_POLY_OVERLAP_X_SPIN, 1.0f,
		p_end,
	pb_poly_overlap_y, _T("polyOverlapY"), TYPE_FLOAT, 0, IDS_POLY_OVERLAP_Y,
		p_default, 0.0f,
		p_range, -100.0f, 90.0f,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_POLY_OVERLAP_Y_EDIT, IDC_POLY_OVERLAP_Y_SPIN, 1.0f,
		p_end,

	// --- Edge rollout: automatic spacing ---
	pb_edge_auto_spacing, _T("edgeAutoSpacing"), TYPE_BOOL, 0, IDS_EDGE_AUTO_SPACING,
		p_default, FALSE,
		p_ui, map_edge, TYPE_CHECKBUTTON, IDC_EDGE_AUTO_SPACING,
		p_end,
	pb_edge_overlap, _T("edgeOverlap"), TYPE_FLOAT, 0, IDS_EDGE_OVERLAP,
		p_default, 0.0f,
		p_range, -100.0f, 90.0f,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_FLOAT, IDC_EDGE_OVERLAP_EDIT, IDC_EDGE_OVERLAP_SPIN, 1.0f,
		p_end,

	// --- Material ID of the copies (0 = the object's own IDs) ---
	pb_edge_mtl_id, _T("edgeMaterialID"), TYPE_INT, 0, IDS_EDGE_MTL_ID,
		p_default, 0,
		p_range, 0, 65535,
		p_ui, map_edge, TYPE_SPINNER, EDITTYPE_INT, IDC_EDGE_MTL_ID_EDIT, IDC_EDGE_MTL_ID_SPIN, 1.0f,
		p_end,
	pb_poly_mtl_id, _T("polyMaterialID"), TYPE_INT, 0, IDS_POLY_MTL_ID,
		p_default, 0,
		p_range, 0, 65535,
		p_ui, map_poly, TYPE_SPINNER, EDITTYPE_INT, IDC_POLY_MTL_ID_EDIT, IDC_POLY_MTL_ID_SPIN, 1.0f,
		p_end,

	p_end
);

// Rollout used for each sub-object level (index = SelLevel)
struct LevelRollout { int mapID; int dialogID; int titleID; };
static const LevelRollout kLevelRollouts[] =
{
	{ -1,       0,              0               }, // object level: none
	{ map_edge, IDD_EDGE_PANEL, IDS_EDGE_PARAMS },
	{ map_poly, IDD_POLY_PANEL, IDS_POLY_PARAMS },
};

//=============================================================================
// RoofDesigner
//=============================================================================

namespace
{
	void RegisterSceneCallbacks();
	void UnregisterSceneCallbacks();
}

std::set<RoofDesigner*>& RoofDesigner::Instances()
{
	static std::set<RoofDesigner*> instances;
	return instances;
}

RoofDesigner::RoofDesigner()
{
	GetRoofDesignerDesc()->MakeAutoParamBlocks(this);
	// The scene callbacks exist while any RoofDesigner does
	if (Instances().empty())
		RegisterSceneCallbacks();
	Instances().insert(this);
}

RoofDesigner::~RoofDesigner()
{
	Instances().erase(this);
	if (Instances().empty())
		UnregisterSceneCallbacks();
}

Interval RoofDesigner::LocalValidity(TimeValue t)
{
	// While being edited, NEVER forces a cache to be built below this modifier.
	if (TestAFlag(A_MOD_BEING_EDITED))
		return NEVER;

	// The result also depends on the distributed objects (their shape and pivot)
	return NodesValidity(t);
}

Interval RoofDesigner::NodesValidity(TimeValue t)
{
	Interval valid = FOREVER;
	if (!pblock)
		return valid;

	auto addNode = [&](INode* n)
	{
		if (!n) return;
		ObjectState os = n->EvalWorldState(t);
		if (os.obj) valid &= os.obj->ObjectValidity(t);
		n->GetObjectTM(t, &valid);
		n->GetNodeTM(t, &valid);
	};

	addNode(pblock->GetINode(pb_edge_object, t));
	for (int i = 0; i < pblock->Count(pb_edge_nodes); ++i)
		addNode(pblock->GetINode(pb_edge_nodes, t, i));
	addNode(pblock->GetINode(pb_poly_object, t));
	for (int i = 0; i < pblock->Count(pb_poly_nodes); ++i)
		addNode(pblock->GetINode(pb_poly_nodes, t, i));
	return valid;
}

//--- Distribution: shared ----------------------------------------------------

INode* RoofDesigner::SavedNode(ParamID tab, int index)
{
	if (!pblock || index < 0 || index >= pblock->Count(tab))
		return nullptr;
	return pblock->GetINode(tab, 0, index);
}

int RoofDesigner::SavedNodeIndex(ParamID tab, INode* node)
{
	if (!node)
		return -1;
	const int count = pblock->Count(tab);
	for (int i = 0; i < count; ++i)
		if (pblock->GetINode(tab, 0, i) == node)
			return i;
	pblock->Append(tab, 1, &node);
	return count;
}

namespace
{
	// The picked object's mesh in its pivot space, ready to be copied
	bool GetSourceMesh(INode* node, TimeValue t, MNMesh& out)
	{
		ObjectState os = node->EvalWorldState(t);
		if (!os.obj || os.obj->SuperClassID() != GEOMOBJECT_CLASS_ID || !os.obj->CanConvertToType(polyObjectClassID))
			return false;

		PolyObject* poly = static_cast<PolyObject*>(os.obj->ConvertToType(t, polyObjectClassID));
		if (!poly)
			return false;
		out = poly->GetMesh();
		if (poly != os.obj)
			poly->MaybeAutoDelete();

		if (!out.GetFlag(MN_MESH_FILLED_IN))
			out.FillInMesh();

		// The object as it looks in the scene: its rotation, scale and object
		// offset (pivot -> geometry), but not its position, so copies sit on
		// the roof by their pivot
		Matrix3 tm = node->GetObjectTM(t);
		tm.NoTrans();
		out.Transform(tm);

		// A mirrored object (negative scale) turns its faces inside out: flip them back
		if (tm.Parity())
		{
			for (int fi = 0; fi < out.numf; ++fi)
				out.f[fi].SetFlag(MN_SEL); // (cleared below)
			out.FlipFaceNormals(MN_SEL);
		}

		// Don't carry the source's selection into the roof
		out.ClearVFlags(MN_SEL);
		out.ClearEFlags(MN_SEL);
		out.ClearFFlags(MN_SEL);
		return out.numv > 0;
	}

	// Appending a mesh without a map channel the roof has would drop that
	// channel from the roof, so give the copy every channel the roof uses.
	void MatchMapChannels(MNMesh& out, const MNMesh& roof)
	{
		if (out.MNum() < roof.MNum())
			out.SetMapNum(roof.MNum());
		for (int mp = -NUM_HIDDENMAPS; mp < roof.MNum(); ++mp)
		{
			const MNMap* rm = roof.M(mp);
			const MNMap* om = out.M(mp);
			if (rm && !rm->GetFlag(MN_DEAD) && (!om || om->GetFlag(MN_DEAD)))
				out.InitMap(mp);
		}
	}

	// A closed box filling 'b': the dummy that stands in for an object
	void BuildDummyBox(const Box3& b, MNMesh& out)
	{
		out.Clear();
		out.setNumVerts(8);
		for (int i = 0; i < 8; ++i)
			out.v[i].p = Point3((i & 1) ? b.pmax.x : b.pmin.x,
			                    (i & 2) ? b.pmax.y : b.pmin.y,
			                    (i & 4) ? b.pmax.z : b.pmin.z);
		// Counter-clockwise seen from outside
		out.NewQuad(0, 2, 3, 1); // bottom
		out.NewQuad(4, 5, 7, 6); // top
		out.NewQuad(0, 1, 5, 4); // front (-Y)
		out.NewQuad(2, 6, 7, 3); // back (+Y)
		out.NewQuad(0, 4, 6, 2); // left (-X)
		out.NewQuad(1, 3, 7, 5); // right (+X)
		out.FillInMesh();
	}

	// Converts each picked object to a mesh (or its dummy box) once per evaluation
	class SourceMeshCache
	{
	public:
		SourceMeshCache(TimeValue t, const MNMesh& roof) : t(t), roof(roof) {}

		// The object's mesh, or with 'dummy' a box the size of it.
		// nullptr if the object can't be used (not geometry, empty, ...)
		const MNMesh* Get(INode* node, bool dummy)
		{
			const auto key = std::make_pair(node, dummy);
			auto it = meshes.find(key);
			if (it == meshes.end())
			{
				MNMesh m;
				if (dummy)
				{
					// Size of the real object, in its pivot space
					if (const MNMesh* real = Get(node, false))
						BuildDummyBox(const_cast<MNMesh*>(real)->getBoundingBox(), m);
				}
				else if (!GetSourceMesh(node, t, m))
					m.Clear();
				if (m.numv > 0)
					MatchMapChannels(m, roof);
				it = meshes.emplace(key, std::move(m)).first;
			}
			return it->second.numv > 0 ? &it->second : nullptr;
		}

	private:
		TimeValue t;
		const MNMesh& roof;
		std::map<std::pair<INode*, bool>, MNMesh> meshes;
	};

	// Collects the copies, then appends them to the roof in one go
	class CopyCollector
	{
	public:
		void Add(const MNMesh& copy)
		{
			if (any) added += copy;
			else { added = copy; any = true; }
		}
		void AppendTo(MNMesh& mesh)
		{
			if (!any)
				return;
			mesh += added;
			if (!mesh.GetFlag(MN_MESH_FILLED_IN))
				mesh.FillInMesh();
		}

	private:
		MNMesh added;
		bool any = false;
	};

	// Rotation around the copy's pivot, then offset; both in edge / polygon space
	Matrix3 CopyLocalTM(const float rot[3], const float offset[3])
	{
		Matrix3 tm; // identity
		tm.RotateX(rot[0]);
		tm.RotateY(rot[1]);
		tm.RotateZ(rot[2]);
		tm.Translate(Point3(offset[0], offset[1], offset[2]));
		return tm;
	}

	// Delete every vertex no living face uses, so no loose points are left
	// behind after cutting (a safety net after DeleteFlaggedFaces).
	void RemoveUnusedVerts(MNMesh& m)
	{
		BitArray used(m.numv);
		for (int fi = 0; fi < m.numf; ++fi)
		{
			const MNFace& f = m.f[fi];
			if (f.GetFlag(MN_DEAD))
				continue;
			for (int c = 0; c < f.deg; ++c)
				used.Set(f.vtx[c]);
		}
		bool any = false;
		for (int vi = 0; vi < m.numv; ++vi)
			if (!used[vi] && !m.v[vi].GetFlag(MN_DEAD))
			{
				m.v[vi].SetFlag(MN_DEAD);
				any = true;
			}
		if (any)
			m.CollapseDeadStructs();
	}

	// Delete the faces whose centre satisfies 'outside', with their unused
	// edges and vertices. After slicing, a face lies wholly on one side of each
	// cut plane, so its centre tells which side.
	template <class Pred>
	void DeleteFacesWhere(MNMesh& m, Pred outside)
	{
		// Face selection is free: it was cleared in GetSourceMesh
		m.ClearFFlags(MN_SEL);
		for (int fi = 0; fi < m.numf; ++fi)
		{
			MNFace& f = m.f[fi];
			if (f.GetFlag(MN_DEAD) || f.deg == 0)
				continue;
			Point3 c(0, 0, 0);
			for (int k = 0; k < f.deg; ++k)
				c += m.v[f.vtx[k]].p;
			c /= static_cast<float>(f.deg);
			if (outside(c))
				f.SetFlag(MN_SEL);
		}
		m.DeleteFlaggedFaces(MN_SEL);
		m.CollapseDeadStructs();
		RemoveUnusedVerts(m);
	}

	// Cap the holes whose border vertices all satisfy 'onCut'. Borders the
	// object already had stay open.
	template <class Pred>
	void CapHolesWhere(MNMesh& m, Pred onCut)
	{
		m.ClearVFlags(MN_SEL);
		for (int i = 0; i < m.numv; ++i)
			if (!m.v[i].GetFlag(MN_DEAD) && onCut(m.v[i].p))
				m.v[i].SetFlag(MN_SEL);
		MNMeshBorder border;
		m.GetBorderFromSelectedVerts(border);
		m.FillInBorders(&border);

		m.ClearVFlags(MN_SEL);
		m.ClearEFlags(MN_SEL);
		m.ClearFFlags(MN_SEL);
		m.CollapseDeadStructs();
	}

	// Bounding box of a mesh after a transform
	Box3 TransformedBox(const MNMesh& m, const Matrix3& tm)
	{
		Box3 box;
		for (int i = 0; i < m.numv; ++i)
			if (!m.v[i].GetFlag(MN_DEAD))
				box += m.v[i].p * tm;
		return box;
	}

	// Lowest and highest value of dot(n, p) over the mesh's vertices
	void PlaneRange(const MNMesh& m, const Point3& n, float& lo, float& hi)
	{
		lo = 1.0e30f;
		hi = -1.0e30f;
		for (int i = 0; i < m.numv; ++i)
		{
			if (m.v[i].GetFlag(MN_DEAD))
				continue;
			const float d = DotProd(n, m.v[i].p);
			lo = std::min(lo, d);
			hi = std::max(hi, d);
		}
	}
}

//--- Edge distribution -------------------------------------------------------

EdgeProps RoofDesigner::PanelProps(TimeValue t)
{
	EdgeProps p;
	p.node      = -1; // filled in by the caller when saving
	p.spacing   = pblock->GetFloat(pb_edge_spacing, t);
	p.count     = pblock->GetInt(pb_edge_count, t);
	p.trim      = pblock->GetInt(pb_edge_trim, t);
	p.rot[0]    = pblock->GetFloat(pb_edge_rot_x, t);
	p.rot[1]    = pblock->GetFloat(pb_edge_rot_y, t);
	p.rot[2]    = pblock->GetFloat(pb_edge_rot_z, t);
	p.offset[0] = pblock->GetFloat(pb_edge_offset_x, t);
	p.offset[1] = pblock->GetFloat(pb_edge_offset_y, t);
	p.offset[2] = pblock->GetFloat(pb_edge_offset_z, t);
	p.autoSpacing = pblock->GetInt(pb_edge_auto_spacing, t);
	p.overlap   = pblock->GetFloat(pb_edge_overlap, t);
	p.mtlID     = pblock->GetInt(pb_edge_mtl_id, t);
	return p;
}

namespace
{
	// Positions of the copies along an edge, measured from its start.
	//   count == 0: as many as fit at 'spacing' (at least one), centred
	//   count  > 0: exactly 'count' copies 'spacing' apart, centred; they can
	//               run past the edge ends if count * spacing is longer
	std::vector<float> CopyPositions(float length, float spacing, int count)
	{
		if (spacing < 0.01f)
			spacing = 0.01f;
		if (count <= 0)
		{
			count = static_cast<int>(length / spacing);
			if (count < 1)
				count = 1;
		}

		const float start = (length - (count - 1) * spacing) * 0.5f;
		std::vector<float> positions(count);
		for (int k = 0; k < count; ++k)
			positions[k] = start + k * spacing;
		return positions;
	}

	// A cut plane: the part of a copy where DotProd(n, p) > off is cut away
	struct CutPlane
	{
		Point3 n;
		float off;
	};

	// Cut a copy by planes one after another, capping each cut, so every cap
	// is flat. Right for a convex region (the inner sides of all planes).
	// Returns false if nothing of the copy is left.
	bool ClipConvex(MNMesh& m, const CutPlane* planes, int count, float tol)
	{
		for (int i = 0; i < count; ++i)
		{
			Point3 n = planes[i].n;
			const float off = planes[i].off;
			float lo, hi;
			PlaneRange(m, n, lo, hi);
			if (hi <= off + tol)
				continue; // wholly on the inner side
			if (lo >= off - tol)
				return false; // wholly outside

			// Slice only splits faces along the plane (as Edit Poly uses it);
			// the faces beyond it are then deleted here.
			m.Slice(n, off, MNEPS, false, false);
			DeleteFacesWhere(m, [&](const Point3& c) { return DotProd(n, c) > off; });
			if (m.numf == 0)
				return false;
			CapHolesWhere(m, [&](const Point3& p) { return fabsf(DotProd(n, p) - off) < tol; });
		}
		return m.numf > 0;
	}

	// Give every face of a copy one material ID (1-based; 0 = keep the object's own)
	void SetMaterialID(MNMesh& m, int mtlID)
	{
		if (mtlID <= 0)
			return;
		for (int fi = 0; fi < m.numf; ++fi)
			m.f[fi].material = static_cast<MtlID>(mtlID - 1);
	}

	// A unit vector at right angles to v
	Point3 Perpendicular(const Point3& v)
	{
		return Normalize(CrossProd(v, fabsf(v.x) < 0.9f ? Point3(1, 0, 0) : Point3(0, 1, 0)));
	}

	// Edge frame: X along the edge, Z up from the roof surface, Y sideways,
	// origin at the edge start. An edge without faces uses 'up' (world up).
	bool EdgeFrame(MNMesh& mesh, int ei, const Point3& up, Matrix3& frame, float& length)
	{
		const MNEdge& e = mesh.e[ei];
		const Point3 p1 = mesh.v[e.v1].p;
		const Point3 p2 = mesh.v[e.v2].p;
		Point3 x = p2 - p1;
		length = Length(x);
		if (length < 1e-5f)
			return false;
		x /= length;

		Point3 z(0, 0, 0);
		if (e.f1 >= 0) z += mesh.GetFaceNormal(e.f1, true);
		if (e.f2 >= 0) z += mesh.GetFaceNormal(e.f2, true);
		if (Length(z) < 1e-5f || fabsf(DotProd(Normalize(z), x)) > 0.999f)
			z = (fabsf(DotProd(up, x)) < 0.999f) ? up : Perpendicular(x);

		Point3 y = Normalize(CrossProd(z, x));
		z = CrossProd(x, y);

		frame.SetRow(0, x);
		frame.SetRow(1, y);
		frame.SetRow(2, z);
		frame.SetRow(3, p1);
		return true;
	}

	// The cut plane at one end of an edge, in edge space.
	//   v:   the end vertex; xEnd: its x in edge space (0 or the length)
	//   out: the direction leaving the edge at v (object space)
	//   neighbours: the other edges at v that also carry copies
	// With a neighbour, the plane bisects the angle between the two edges (a
	// mitre), so the copies of both edges meet without a gap or an overlap.
	// With several, the one that continues this edge most straight is used.
	// Without one, the plane is square to the edge.
	CutPlane EndPlane(const MNMesh& mesh, int v, const Point3& out, const std::vector<int>& neighbours,
		const Matrix3& frame, float xEnd)
	{
		Point3 n = out;
		float best = -2.0f;
		Point3 bestDir(0, 0, 0);
		for (int ej : neighbours)
		{
			Point3 dir = mesh.v[mesh.e[ej].OtherVert(v)].p - mesh.v[v].p;
			if (Length(dir) < 1e-6f)
				continue;
			dir = Normalize(dir);
			const float dp = DotProd(out, dir);
			if (dp > best) { best = dp; bestDir = dir; }
		}
		if (best > -2.0f)
		{
			const Point3 bisector = out + bestDir;
			// An edge folding back onto this one gets a square cut
			if (Length(bisector) > 1e-3f && DotProd(Normalize(bisector), out) > 0.05f)
				n = Normalize(bisector);
		}

		// Into edge space (the frame's rows are orthonormal)
		const Point3 nl(DotProd(n, frame.GetRow(0)), DotProd(n, frame.GetRow(1)), DotProd(n, frame.GetRow(2)));
		return { nl, nl.x * xEnd }; // the end vertex is at (xEnd, 0, 0)
	}
}

// Settings and object for one edge: the panel values while previewing a
// selected edge, otherwise the edge's saved settings. False if none apply.
bool RoofDesigner::PropsForEdge(int ei, RoofDesignerData* d, bool preview, const EdgeProps& panel, INode* panelNode,
	const EdgeProps*& props, INode*& node)
{
	if (preview && ei < d->edgeSel.GetSize() && d->edgeSel[ei])
	{
		props = &panel;
		node = panelNode;
	}
	else
	{
		auto it = d->edgeProps.find(ei);
		if (it == d->edgeProps.end())
			return false;
		props = &it->second;
		node = SavedNode(pb_edge_nodes, props->node);
	}
	return node != nullptr;
}

void RoofDesigner::DistributeAlongEdges(TimeValue t, MNMesh& mesh, RoofDesignerData* d, const Point3& up,
	SourceMeshCache& sources, CopyCollector& out)
{
	// While editing at the Edge level, selected edges preview the panel values
	const bool preview = ip && editMod == this && selLevel == SEL_EDGE;
	const EdgeProps panel = PanelProps(t);
	INode* panelNode = preview ? pblock->GetINode(pb_edge_object, t) : nullptr;
	const bool dummies = !ShowRealObjects() && pblock->GetInt(pb_edge_proxy, t) != 0;

	// First the edges that get copies, so each edge knows its neighbours (for mitres)
	struct EdgeJob
	{
		int ei;
		const EdgeProps* props;
		const MNMesh* src;
	};
	std::vector<EdgeJob> jobs;
	std::map<int, std::vector<int>> edgesAtVert; // vertex -> edges with copies
	for (int ei = 0; ei < mesh.nume; ++ei)
	{
		if (mesh.e[ei].GetFlag(MN_DEAD))
			continue;
		const EdgeProps* props = nullptr;
		INode* node = nullptr;
		if (!PropsForEdge(ei, d, preview, panel, panelNode, props, node))
			continue;
		const MNMesh* src = sources.Get(node, dummies);
		if (!src)
			continue;
		jobs.push_back({ ei, props, src });
		edgesAtVert[mesh.e[ei].v1].push_back(ei);
		edgesAtVert[mesh.e[ei].v2].push_back(ei);
	}

	for (const EdgeJob& job : jobs)
	{
		const EdgeProps* props = job.props;
		const MNMesh* src = job.src;
		Matrix3 frame;
		float length;
		if (!EdgeFrame(mesh, job.ei, up, frame, length))
			continue;

		// Cut planes at both ends (mitred where another edge with copies meets this one)
		CutPlane ends[2];
		if (props->trim)
		{
			const MNEdge& e = mesh.e[job.ei];
			const Point3 x = frame.GetRow(0);
			auto others = [&](int v)
			{
				std::vector<int> list;
				for (int ej : edgesAtVert[v])
					if (ej != job.ei)
						list.push_back(ej);
				return list;
			};
			ends[0] = EndPlane(mesh, e.v1, -x, others(e.v1), frame, 0.0f);
			ends[1] = EndPlane(mesh, e.v2, x, others(e.v2), frame, length);
		}

		const Matrix3 local = CopyLocalTM(props->rot, props->offset);
		float spacing = props->spacing;
		if (props->autoSpacing)
		{
			// The copy's length along the edge as placed (its rotation applied),
			// less the overlap, so copies sit end to end or overlap
			const Box3 copyBox = TransformedBox(*src, local);
			const float size = copyBox.IsEmpty() ? 0.0f : copyBox.pmax.x - copyBox.pmin.x;
			if (size > 1e-3f) // no length along the edge: keep the spinner value
				spacing = std::max(0.01f, size * (1.0f - props->overlap * 0.01f));
		}
		for (float pos : CopyPositions(length, spacing, props->count))
		{
			Matrix3 place = local;
			place.Translate(Point3(pos, 0.0f, 0.0f));

			MNMesh copy(*src);
			copy.Transform(place); // edge space
			if (props->trim && !ClipConvex(copy, ends, 2, 1e-3f))
				continue;
			SetMaterialID(copy, props->mtlID);
			copy.Transform(frame); // onto the roof
			out.Add(copy);
		}
	}
}

//--- Polygon distribution ----------------------------------------------------

PolyProps RoofDesigner::PolyPanelProps(TimeValue t)
{
	PolyProps p;
	p.node       = -1; // filled in by the caller when saving
	p.spacing[0] = pblock->GetFloat(pb_poly_spacing_x, t);
	p.spacing[1] = pblock->GetFloat(pb_poly_spacing_y, t);
	p.stagger    = pblock->GetFloat(pb_poly_stagger, t);
	p.trim       = pblock->GetInt(pb_poly_trim, t);
	p.rot[0]     = pblock->GetFloat(pb_poly_rot_x, t);
	p.rot[1]     = pblock->GetFloat(pb_poly_rot_y, t);
	p.rot[2]     = pblock->GetFloat(pb_poly_rot_z, t);
	p.offset[0]  = pblock->GetFloat(pb_poly_offset_x, t);
	p.offset[1]  = pblock->GetFloat(pb_poly_offset_y, t);
	p.offset[2]  = pblock->GetFloat(pb_poly_offset_z, t);
	p.autoSpacing = pblock->GetInt(pb_poly_auto_spacing, t);
	p.overlap[0] = pblock->GetFloat(pb_poly_overlap_x, t);
	p.overlap[1] = pblock->GetFloat(pb_poly_overlap_y, t);
	p.mtlID      = pblock->GetInt(pb_poly_mtl_id, t);
	return p;
}

namespace
{
	// Safety limit, so a tiny spacing on a big polygon can't hang Max
	const int kMaxCopiesPerPolygon = 20000;

	// A polygon in its own space ("polygon space"):
	//   X = horizontal, along the rows (parallel to the eave)
	//   Y = up the slope
	//   Z = the polygon normal
	// A flat polygon has no slope: X then runs along its longest side.
	struct PolygonFrame
	{
		Matrix3 frame;            // polygon space -> object space
		std::vector<Point2> pts;  // corners in polygon space (x, y), counter-clockwise
		float xmin = 0, xmax = 0, ymin = 0, ymax = 0;
		float eaveX0 = 0, eaveX1 = 0; // x range of the lowest side (the eave)
		bool convex = true;
		float tol = 1e-3f;
	};

	float DistToSegment(const Point2& p, const Point2& a, const Point2& b)
	{
		const Point2 ab = b - a;
		const float len2 = ab.x * ab.x + ab.y * ab.y;
		float s = len2 > 0.0f ? ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2 : 0.0f;
		s = std::max(0.0f, std::min(1.0f, s));
		const float dx = a.x + ab.x * s - p.x;
		const float dy = a.y + ab.y * s - p.y;
		return sqrtf(dx * dx + dy * dy);
	}

	// Inside the polygon, or within 'tol' of its border
	bool InsidePolygon(const std::vector<Point2>& poly, const Point2& p, float tol)
	{
		bool in = false;
		const size_t n = poly.size();
		for (size_t i = 0, j = n - 1; i < n; j = i++)
		{
			const Point2& a = poly[i];
			const Point2& b = poly[j];
			if (tol > 0.0f && DistToSegment(p, a, b) <= tol)
				return true;
			if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
				in = !in;
		}
		return in;
	}

	// up: world up in object space, so "horizontal" and "up the slope" are
	// the world's even if the roof object is tilted
	bool MakePolygonFrame(MNMesh& mesh, int fi, const Point3& up, PolygonFrame& pf)
	{
		const MNFace& f = mesh.f[fi];
		if (f.deg < 3)
			return false;
		Point3 n = mesh.GetFaceNormal(fi, true);
		if (Length(n) < 0.5f)
			return false; // degenerate
		n = Normalize(n);

		Point3 x;
		if (fabsf(DotProd(n, up)) < 0.999f)
		{
			// Sloped (or a wall): rows run horizontally
			x = Normalize(CrossProd(up, n));
		}
		else
		{
			// Flat: rows run along the longest side
			float best = 0.0f;
			for (int c = 0; c < f.deg; ++c)
			{
				Point3 d = mesh.v[f.vtx[(c + 1) % f.deg]].p - mesh.v[f.vtx[c]].p;
				d -= n * DotProd(d, n);
				const float len = Length(d);
				if (len > best) { best = len; x = d; }
			}
			if (best < 1e-5f)
				return false;
			x /= best;
		}
		// Up the slope. On a flat polygon this points into the polygon from
		// its longest side, which therefore becomes the "lowest" side.
		const Point3 y = CrossProd(n, x);

		const Point3 origin = mesh.v[f.vtx[0]].p;
		pf.frame.SetRow(0, x);
		pf.frame.SetRow(1, y);
		pf.frame.SetRow(2, n);
		pf.frame.SetRow(3, origin);

		pf.pts.resize(f.deg);
		for (int c = 0; c < f.deg; ++c)
		{
			const Point3 d = mesh.v[f.vtx[c]].p - origin;
			pf.pts[c] = Point2(DotProd(d, x), DotProd(d, y));
		}

		// The corners go counter-clockwise around the normal; make sure
		float area2 = 0.0f;
		for (int c = 0; c < f.deg; ++c)
		{
			const Point2& a = pf.pts[c];
			const Point2& b = pf.pts[(c + 1) % f.deg];
			area2 += a.x * b.y - b.x * a.y;
		}
		if (fabsf(area2) < 1e-8f)
			return false;
		if (area2 < 0.0f)
			std::reverse(pf.pts.begin(), pf.pts.end());

		const int np = static_cast<int>(pf.pts.size());
		pf.xmin = pf.xmax = pf.pts[0].x;
		pf.ymin = pf.ymax = pf.pts[0].y;
		for (const Point2& p : pf.pts)
		{
			pf.xmin = std::min(pf.xmin, p.x); pf.xmax = std::max(pf.xmax, p.x);
			pf.ymin = std::min(pf.ymin, p.y); pf.ymax = std::max(pf.ymax, p.y);
		}
		pf.tol = std::max(1e-3f, 1e-5f * ((pf.xmax - pf.xmin) + (pf.ymax - pf.ymin)));

		// The eave: the side with the lowest midpoint
		float lowest = 1.0e30f;
		for (int c = 0; c < np; ++c)
		{
			const Point2& a = pf.pts[c];
			const Point2& b = pf.pts[(c + 1) % np];
			const float mid = (a.y + b.y) * 0.5f;
			if (mid < lowest - pf.tol)
			{
				lowest = mid;
				pf.eaveX0 = std::min(a.x, b.x);
				pf.eaveX1 = std::max(a.x, b.x);
			}
		}

		// Convex unless some corner turns clockwise
		pf.convex = true;
		for (int c = 0; c < np; ++c)
		{
			const Point2& a = pf.pts[c];
			const Point2& b = pf.pts[(c + 1) % np];
			const Point2& e = pf.pts[(c + 2) % np];
			const float cross = (b.x - a.x) * (e.y - b.y) - (b.y - a.y) * (e.x - b.x);
			if (cross < -pf.tol * pf.tol)
			{
				pf.convex = false;
				break;
			}
		}
		return true;
	}

	// Pivot positions of the copies on a polygon, in polygon space.
	//   Rows are spacing[1] apart; the first row sits on the lowest corner (the
	//   eave). In a row copies are spacing[0] apart, centred on the eave as on
	//   an edge (as many as fit), and continued to the polygon's sides.
	//   Every other row is shifted by 'stagger' % of spacing[0].
	// Without cutting, a copy is kept when its pivot is on the polygon.
	// With cutting, every copy that may reach into the polygon is kept; the
	// cut removes the rest.
	// copyBox: the copy's bounding box around its pivot (rotation and offset applied)
	std::vector<Point2> GridPositions(const PolygonFrame& pf, const PolyProps& p, const Box3& copyBox)
	{
		std::vector<Point2> out;
		const float sx = std::max(p.spacing[0], 0.01f);
		const float sy = std::max(p.spacing[1], 0.01f);

		const float eaveLen = pf.eaveX1 - pf.eaveX0;
		const int fit = std::max(1, static_cast<int>(eaveLen / sx + 1e-3f));
		const float base = pf.eaveX0 + (eaveLen - (fit - 1) * sx) * 0.5f;
		const float shift = p.stagger * 0.01f * sx;

		// Range the pivots must lie in
		float xlo, xhi, yhi;
		if (p.trim)
		{
			xlo = pf.xmin - copyBox.pmax.x;
			xhi = pf.xmax - copyBox.pmin.x;
			yhi = pf.ymax - copyBox.pmin.y;
		}
		else
		{
			xlo = pf.xmin - pf.tol;
			xhi = pf.xmax + pf.tol;
			yhi = pf.ymax + pf.tol;
		}

		for (int r = 0; ; ++r)
		{
			const float y = pf.ymin + r * sy;
			if (y > yhi)
				break;
			const float rowBase = base + ((r & 1) ? shift : 0.0f);
			const int j0 = static_cast<int>(ceilf((xlo - rowBase) / sx));
			const int j1 = static_cast<int>(floorf((xhi - rowBase) / sx));
			for (int j = j0; j <= j1; ++j)
			{
				const Point2 g(rowBase + j * sx, y);
				if (!p.trim && !InsidePolygon(pf.pts, g, pf.tol))
					continue;
				out.push_back(g);
				if (static_cast<int>(out.size()) >= kMaxCopiesPerPolygon)
					return out;
			}
		}
		return out;
	}

	// A concave cut is capped all at once, so a cap that turns a corner of the
	// polygon comes out as one bent face. Split such faces along the corner
	// line - between two of their corners that both lie on the same two cut
	// planes - so every cap is flat.
	// firstCap: the first face the capping added
	void SplitBentCaps(MNMesh& m, int firstCap, const std::vector<CutPlane>& cuts, float tol)
	{
		auto onPlane = [&](int v, const CutPlane& pl) { return fabsf(DotProd(pl.n, m.v[v].p) - pl.off) < tol; };

		std::vector<int> todo;
		for (int f = firstCap; f < m.numf; ++f)
			todo.push_back(f);
		for (int guard = 0; !todo.empty() && guard < 10000; ++guard)
		{
			const int f = todo.back();
			todo.pop_back();
			if (m.f[f].GetFlag(MN_DEAD) || m.f[f].deg < 4)
				continue;
			const int deg = m.f[f].deg;
			std::vector<int> vtx(m.f[f].vtx, m.f[f].vtx + deg);

			// Flat already: one plane holds all its corners
			bool flat = false;
			for (const CutPlane& pl : cuts)
			{
				bool all = true;
				for (int k = 0; k < deg && all; ++k)
					all = onPlane(vtx[k], pl);
				if (all) { flat = true; break; }
			}
			if (flat)
				continue;

			// Two corners, not neighbours, on the same two planes: split between them
			bool split = false;
			for (int a = 0; a < deg && !split; ++a)
				for (int b = a + 2; b < deg && !split; ++b)
				{
					if ((a + deg - b) % deg < 2)
						continue; // neighbours across the wrap-around
					int shared = 0;
					for (const CutPlane& pl : cuts)
						if (onPlane(vtx[a], pl) && onPlane(vtx[b], pl))
							++shared;
					if (shared < 2)
						continue;
					int nf = -1, ne = -1;
					m.SeparateFace(f, a, b, nf, ne);
					todo.push_back(f);
					if (nf >= 0)
						todo.push_back(nf);
					split = true;
				}
		}
	}

	// Cut a copy (given in polygon space) at the polygon border and cap the
	// holes the cut leaves. The cut planes stand on the polygon's sides,
	// perpendicular to the polygon.
	// Convex polygons are cut one side at a time, so every cap is flat.
	// Concave polygons are sliced along every side's line first and the parts
	// outside the polygon removed together; caps that turn a corner are then
	// split at the corner, so they are flat too.
	// Returns false if nothing of the copy is left on the polygon.
	bool CutAndCapToPolygon(MNMesh& m, const PolygonFrame& pf)
	{
		const float tol = pf.tol;
		const Box3 box = m.getBoundingBox();
		if (box.pmax.x <= pf.xmin + tol || box.pmin.x >= pf.xmax - tol ||
			box.pmax.y <= pf.ymin + tol || box.pmin.y >= pf.ymax - tol)
			return false; // entirely beside the polygon

		// One cut plane per side
		std::vector<CutPlane> sides;
		const int np = static_cast<int>(pf.pts.size());
		for (int i = 0; i < np; ++i)
		{
			const Point2& a = pf.pts[i];
			const Point2& b = pf.pts[(i + 1) % np];
			const float len = sqrtf((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
			if (len < 1e-6f)
				continue;
			// Outward normal of a counter-clockwise polygon's side
			const Point3 n((b.y - a.y) / len, -(b.x - a.x) / len, 0.0f);
			sides.push_back({ n, n.x * a.x + n.y * a.y });
		}

		if (pf.convex)
			return ClipConvex(m, sides.data(), static_cast<int>(sides.size()), tol);

		// Concave: slice along every side the copy crosses, then remove what is
		// outside the polygon
		std::vector<CutPlane> cuts;
		for (const CutPlane& side : sides)
		{
			Point3 n = side.n;
			float lo, hi;
			PlaneRange(m, n, lo, hi);
			if (hi <= side.off + tol || lo >= side.off - tol)
				continue; // doesn't cross this side's line
			m.Slice(n, side.off, MNEPS, false, false);
			cuts.push_back(side);
		}
		if (cuts.empty())
		{
			// Crosses no side: wholly inside or wholly outside
			Point3 c(0, 0, 0);
			int count = 0;
			for (int i = 0; i < m.numv; ++i)
				if (!m.v[i].GetFlag(MN_DEAD)) { c += m.v[i].p; ++count; }
			return count > 0 && InsidePolygon(pf.pts, Point2(c.x / count, c.y / count), tol);
		}
		DeleteFacesWhere(m, [&](const Point3& c) { return !InsidePolygon(pf.pts, Point2(c.x, c.y), 0.0f); });
		if (m.numf == 0)
			return false;
		const int firstCap = m.numf;
		CapHolesWhere(m, [&](const Point3& p)
		{
			for (const CutPlane& pl : cuts)
				if (fabsf(DotProd(pl.n, p) - pl.off) < tol)
					return true;
			return false;
		});
		SplitBentCaps(m, firstCap, cuts, tol);
		return m.numf > 0;
	}

	// The settings with the spacing to use: with auto spacing, the copy's
	// width (X) and length (Y) as placed on the polygon (its rotation
	// applied), less the overlap, so copies sit edge to edge or overlap.
	// copyBox: the copy's bounding box in polygon space.
	PolyProps EffectiveSpacing(const PolyProps& p, const Box3& copyBox)
	{
		PolyProps e = p;
		if (!p.autoSpacing || copyBox.IsEmpty())
			return e;
		const float size[2] = { copyBox.pmax.x - copyBox.pmin.x, copyBox.pmax.y - copyBox.pmin.y };
		for (int k = 0; k < 2; ++k)
		{
			// A flat side (e.g. a plane seen edge-on) has no size: keep the spinner value
			if (size[k] > 1e-3f)
				e.spacing[k] = std::max(0.01f, size[k] * (1.0f - p.overlap[k] * 0.01f));
		}
		return e;
	}
}

// Settings and object for one polygon: the panel values while previewing a
// selected polygon, otherwise the polygon's saved settings. False if none apply.
bool RoofDesigner::PropsForPoly(int fi, RoofDesignerData* d, bool preview, const PolyProps& panel, INode* panelNode,
	const PolyProps*& props, INode*& node)
{
	if (preview && fi < d->faceSel.GetSize() && d->faceSel[fi])
	{
		props = &panel;
		node = panelNode;
	}
	else
	{
		auto it = d->polyProps.find(fi);
		if (it == d->polyProps.end())
			return false;
		props = &it->second;
		node = SavedNode(pb_poly_nodes, props->node);
	}
	return node != nullptr;
}

void RoofDesigner::DistributeOverPolygons(TimeValue t, MNMesh& mesh, RoofDesignerData* d, const Point3& up,
	SourceMeshCache& sources, CopyCollector& out)
{
	// While editing at the Polygon level, selected polygons preview the panel values
	const bool preview = ip && editMod == this && selLevel == SEL_POLY;
	const PolyProps panel = PolyPanelProps(t);
	INode* panelNode = preview ? pblock->GetINode(pb_poly_object, t) : nullptr;
	const bool dummies = !ShowRealObjects() && pblock->GetInt(pb_poly_proxy, t) != 0;

	for (int fi = 0; fi < mesh.numf; ++fi)
	{
		if (mesh.f[fi].GetFlag(MN_DEAD))
			continue;

		const PolyProps* props = nullptr;
		INode* node = nullptr;
		if (!PropsForPoly(fi, d, preview, panel, panelNode, props, node))
			continue;

		const MNMesh* src = sources.Get(node, dummies);
		PolygonFrame pf;
		if (!src || !MakePolygonFrame(mesh, fi, up, pf))
			continue;

		const Matrix3 local = CopyLocalTM(props->rot, props->offset);
		const Box3 copyBox = TransformedBox(*src, local);
		for (const Point2& g : GridPositions(pf, EffectiveSpacing(*props, copyBox), copyBox))
		{
			Matrix3 place = local;
			place.Translate(Point3(g.x, g.y, 0.0f));

			MNMesh copy(*src);
			copy.Transform(place); // polygon space
			if (props->trim && !CutAndCapToPolygon(copy, pf))
				continue;
			SetMaterialID(copy, props->mtlID);
			copy.Transform(pf.frame); // onto the roof
			out.Add(copy);
		}
	}
}

//--- Viewport dummies vs. render ---------------------------------------------

bool RoofDesigner::AnyDummies()
{
	return pblock && (pblock->GetInt(pb_edge_proxy, 0) || pblock->GetInt(pb_poly_proxy, 0));
}

void RoofDesigner::NotifyCopiesChanged()
{
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
}

int RoofDesigner::RenderBegin(TimeValue /*t*/, ULONG flags)
{
	if (flags & RENDERBEGIN_IN_MEDIT)
		return 0; // Material Editor sample slots don't use this modifier
	rendering = true;
	if (AnyDummies())
		NotifyCopiesChanged(); // swap the dummies for the real objects
	return 1;
}

int RoofDesigner::RenderEnd(TimeValue /*t*/)
{
	if (!rendering)
		return 0;
	rendering = false;
	if (AnyDummies())
		NotifyCopiesChanged(); // back to dummies in the viewport
	return 1;
}

//--- Scene callbacks ---------------------------------------------------------
// Interactive renderers (ActiveShade) don't call RenderBegin, so their on/off
// notifications switch the dummies for the real objects instead. The roof
// node's rotation decides which way is up; an object-space modifier isn't
// re-evaluated when its node turns, so node transform changes are watched too.

namespace
{
	bool activeShadeFrameBuffer = false;
	bool activeShadeViewport = false;

	void UpdateInteractiveRendering()
	{
		const bool on = activeShadeFrameBuffer || activeShadeViewport;
		if (on == RoofDesigner::interactiveRendering)
			return;
		RoofDesigner::interactiveRendering = on;
		for (RoofDesigner* mod : RoofDesigner::Instances())
			if (mod->AnyDummies())
				mod->NotifyCopiesChanged();
	}

	void OnActiveShadeFrameBuffer(void* /*param*/, NotifyInfo* info)
	{
		if (BOOL* on = GetNotifyParam<NOTIFY_ACTIVESHADE_IN_FRAMEBUFFER_TOGGLED>(info))
			activeShadeFrameBuffer = *on != FALSE;
		UpdateInteractiveRendering();
	}

	void OnActiveShadeViewport(void* /*param*/, NotifyInfo* info)
	{
		if (BOOL* on = GetNotifyParam<NOTIFY_POST_ACTIVESHADE_IN_VIEWPORT_TOGGLED>(info))
			activeShadeViewport = *on != FALSE;
		UpdateInteractiveRendering();
	}

	// World up (+Z) in the object space of a node: the direction in which
	// world height grows fastest, so "horizontal" stays horizontal in the world
	Point3 ObjectSpaceUp(const Matrix3& objectTM)
	{
		Point3 up(objectTM.GetRow(0).z, objectTM.GetRow(1).z, objectTM.GetRow(2).z);
		return (LengthSquared(up) > 1e-12f) ? Normalize(up) : Point3(0, 0, 1);
	}

	// Collects the nodes that (through derived objects) use a modifier
	class NodeCollector : public DependentEnumProc
	{
	public:
		std::vector<INode*> nodes;
		int proc(ReferenceMaker* rmaker) override
		{
			if (rmaker && rmaker->SuperClassID() == BASENODE_CLASS_ID)
			{
				nodes.push_back(static_cast<INode*>(rmaker));
				return DEP_ENUM_SKIP;
			}
			return DEP_ENUM_CONTINUE;
		}
	};

	// The node a modifier's ModContext belongs to. ModifyObject gets no node
	// for object-space modifiers, so it is looked up through the dependents.
	INode* NodeForModContext(Modifier* mod, const ModContext* mc)
	{
		NodeCollector collect;
		mod->DoEnumDependents(&collect);
		for (INode* node : collect.nodes)
		{
			Object* obj = node->GetObjectRef();
			while (obj && obj->SuperClassID() == GEN_DERIVOB_CLASS_ID)
			{
				IDerivedObject* dobj = static_cast<IDerivedObject*>(obj);
				for (int i = 0; i < dobj->NumModifiers(); ++i)
					if (dobj->GetModifier(i) == mod && dobj->GetModContext(i) == mc)
						return node;
				obj = dobj->GetObjRef();
			}
		}
		return nullptr;
	}

	// Re-evaluates the RoofDesigners on a node (and its children) whose up changed
	void CheckNodeUp(INode* node, TimeValue t, std::set<RoofDesigner*>& changed)
	{
		if (!node)
			return;
		Object* obj = node->GetObjectRef();
		while (obj && obj->SuperClassID() == GEN_DERIVOB_CLASS_ID)
		{
			IDerivedObject* dobj = static_cast<IDerivedObject*>(obj);
			for (int i = 0; i < dobj->NumModifiers(); ++i)
			{
				Modifier* m = dobj->GetModifier(i);
				if (!m || m->ClassID() != RoofDesigner_CLASS_ID)
					continue;
				ModContext* mc = dobj->GetModContext(i);
				RoofDesignerData* d = mc ? static_cast<RoofDesignerData*>(mc->localData) : nullptr;
				if (d && !Near(d->lastUp, ObjectSpaceUp(node->GetObjectTM(t)), 1e-4f))
					changed.insert(static_cast<RoofDesigner*>(m));
			}
			obj = dobj->GetObjRef();
		}
		for (int c = 0; c < node->NumberOfChildren(); ++c)
			CheckNodeUp(node->GetChildNode(c), t, changed);
	}

	class NodeTransformWatcher : public INodeEventCallback
	{
	public:
		void ControllerStructured(NodeKeyTab& nodes) override { Check(nodes); }
		void ControllerOtherEvent(NodeKeyTab& nodes) override { Check(nodes); }
		void LinkChanged(NodeKeyTab& nodes) override { Check(nodes); }

	private:
		void Check(NodeKeyTab& nodes)
		{
			if (RoofDesigner::Instances().empty())
				return;
			const TimeValue t = GetCOREInterface()->GetTime();
			std::set<RoofDesigner*> changed;
			for (int i = 0; i < nodes.Count(); ++i)
				CheckNodeUp(NodeEventNamespace::GetNodeByKey(nodes[i]), t, changed);
			for (RoofDesigner* mod : changed)
				mod->NotifyCopiesChanged();
		}
	};

	NodeTransformWatcher nodeWatcher;
	SceneEventNamespace::CallbackKey nodeWatcherKey = 0;
	bool sceneCallbacksOn = false;

	void RegisterSceneCallbacks()
	{
		if (sceneCallbacksOn)
			return;
		sceneCallbacksOn = true;
		RegisterNotification(OnActiveShadeFrameBuffer, nullptr, NOTIFY_ACTIVESHADE_IN_FRAMEBUFFER_TOGGLED);
		RegisterNotification(OnActiveShadeViewport, nullptr, NOTIFY_POST_ACTIVESHADE_IN_VIEWPORT_TOGGLED);
		if (ISceneEventManager* sem = GetISceneEventManager())
			nodeWatcherKey = sem->RegisterCallback(&nodeWatcher, FALSE, 0, FALSE);
	}

	void UnregisterSceneCallbacks()
	{
		if (!sceneCallbacksOn)
			return;
		sceneCallbacksOn = false;
		UnRegisterNotification(OnActiveShadeFrameBuffer, nullptr, NOTIFY_ACTIVESHADE_IN_FRAMEBUFFER_TOGGLED);
		UnRegisterNotification(OnActiveShadeViewport, nullptr, NOTIFY_POST_ACTIVESHADE_IN_VIEWPORT_TOGGLED);
		if (nodeWatcherKey)
		{
			if (ISceneEventManager* sem = GetISceneEventManager())
				sem->UnRegisterCallback(nodeWatcherKey);
			nodeWatcherKey = 0;
		}
	}
}

//--- Evaluation --------------------------------------------------------------

void RoofDesigner::ModifyObject(TimeValue t, ModContext& mc, ObjectState* os, INode* /*node: always null for an OSM*/)
{
	if (!os->obj->IsSubClassOf(polyObjectClassID))
		return;

	PolyObject* pobj = static_cast<PolyObject*>(os->obj);
	MNMesh& mesh = pobj->GetMesh();
	if (!mesh.GetFlag(MN_MESH_FILLED_IN))
		mesh.FillInMesh();

	RoofDesignerData* d = static_cast<RoofDesignerData*>(mc.localData);
	if (!d)
		mc.localData = d = new RoofDesignerData(mesh);

	// Cache the input mesh for hit testing and display
	d->SetCache(mesh);

	// Pass our selection up the stack
	BitArray edgeSel = d->edgeSel;
	BitArray faceSel = d->faceSel;
	edgeSel.SetSize(mesh.ENum(), TRUE);
	faceSel.SetSize(mesh.FNum(), TRUE);
	mesh.EdgeSelect(edgeSel);
	mesh.FaceSelect(faceSel);
	mesh.selLevel = kMeshSelLevel[selLevel];

	// Keep each face's edge-selection flags in sync with the edge selection,
	// because FillInMesh rebuilds edge selection from them.
	for (int fi = 0; fi < mesh.numf; ++fi)
	{
		MNFace& f = mesh.f[fi];
		if (f.GetFlag(MN_DEAD))
			continue;
		for (int c = 0; c < f.deg; ++c)
			f.edgsel.Set(c, mesh.e[f.edg[c]].GetFlag(MN_SEL));
	}

	// Show the selection in the viewport
	mesh.dispFlags &= ~(MNDISP_VERTTICKS | MNDISP_SELVERTS | MNDISP_SELEDGES | MNDISP_SELFACES);
	mesh.SetDispFlag(kLevelDispFlag[selLevel]);

	// Add copies of the edge and polygon objects. They are appended after the
	// roof, so roof edge and face indices (and the selection above) stay valid.
	// World up in the roof's object space: "along the slope" and "up" follow
	// the world, not the roof object's own Z
	Interval upValid = FOREVER;
	Point3 up(0, 0, 1);
	if (INode* node = NodeForModContext(this, &mc))
		up = ObjectSpaceUp(node->GetObjectTM(t, &upValid));
	d->lastUp = up;

	// Settings follow their edges / polygons if the numbers changed below
	d->ResolveSaved(mesh);

	if (pblock)
	{
		SourceMeshCache sources(t, mesh);
		CopyCollector copies;
		DistributeAlongEdges(t, mesh, d, up, sources, copies);
		DistributeOverPolygons(t, mesh, d, up, sources, copies);
		copies.AppendTo(mesh);
	}

	pobj->SetChannelValidity(SELECT_CHAN_NUM, pobj->ChannelValidity(t, SELECT_CHAN_NUM));
	Interval nodesValid = NodesValidity(t);
	nodesValid &= upValid;
	pobj->UpdateValidity(GEOM_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(TOPO_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(TEXMAP_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(VERT_COLOR_CHAN_NUM, nodesValid);
}

void RoofDesigner::NotifyInputChanged(const Interval& /*changeInt*/, PartID partID, RefMessage /*message*/, ModContext* mc)
{
	if (!mc || !mc->localData || partID == PART_SELECT)
		return;
	// Input changed; the cache is rebuilt on the next evaluation
	static_cast<RoofDesignerData*>(mc->localData)->FreeCache();
}

void RoofDesigner::BeginEditParams(IObjParam* iop, ULONG flags, Animatable* prev)
{
	ip = iop;
	editMod = this;

	selectMode = new SelectModBoxCMode(this, ip);

	GetRoofDesignerDesc()->BeginEditParams(ip, this, flags, prev);

	// Restore the last used sub-object level, and show its rollout
	ip->SetSubObjectLevel(selLevel);
	UpdateLevelRollout();

	TimeValue t = ip->GetTime();
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_BEGIN_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_ON);
	SetAFlag(A_MOD_BEING_EDITED);
}

void RoofDesigner::EndEditParams(IObjParam* iop, ULONG flags, Animatable* next)
{
	DestroyLevelRollout();
	GetRoofDesignerDesc()->EndEditParams(iop, this, flags, next);

	iop->DeleteMode(selectMode);
	delete selectMode;
	selectMode = nullptr;

	ip = nullptr;
	editMod = nullptr;
	levelDlgProc.mod = nullptr;

	TimeValue t = iop->GetTime();
	ClearAFlag(A_MOD_BEING_EDITED);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_END_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_OFF);

	// The Edge / Polygon level preview only exists while editing; drop it
	if (selLevel != SEL_OBJECT)
		NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
}

//--- Sub-object levels -------------------------------------------------------

ISubObjType* RoofDesigner::GetSubObjType(int i)
{
	switch (i)
	{
	case -1: // current level
		if (GetSubObjectLevel() > 0)
			return GetSubObjType(GetSubObjectLevel() - 1);
		break;
	case 0: return &SOT_Edge;
	case 1: return &SOT_Poly;
	}
	return nullptr;
}

void RoofDesigner::ActivateSubobjSel(int level, XFormModes& modes)
{
	selLevel = level;

	// In Edge/Polygon levels, the Select tool selects our sub-objects
	if (level != SEL_OBJECT)
		modes = XFormModes(nullptr, nullptr, nullptr, nullptr, nullptr, selectMode);

	UpdateLevelRollout();

	if (ip)
		ip->PipeSelLevelChanged();
	// Entering/leaving the Edge or Polygon level turns its preview on/off, so geometry changes too
	NotifyDependents(FOREVER, PART_SELECT | PART_DISPLAY | PART_SUBSEL_TYPE | PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
}

// Show the rollout that belongs to the current sub-object level
void RoofDesigner::UpdateLevelRollout()
{
	if (!ip || editMod != this)
		return;
	if (levelMap && levelMapLevel == selLevel)
		return; // already showing the right one

	DestroyLevelRollout();

	const LevelRollout& r = kLevelRollouts[selLevel];
	if (r.mapID < 0)
		return;

	levelDlgProc.mod = this;
	levelMap = CreateCPParamMap2(r.mapID, pblock, ip, hInstance,
		MAKEINTRESOURCE(r.dialogID), GetString(r.titleID), 0, &levelDlgProc);
	levelMapLevel = selLevel;

	UpdateLevelStatus();
	UpdateLevelControls();
}

void RoofDesigner::UpdateLevelControls()
{
	if (!pblock || editMod != this || !levelMap)
		return;
	const TimeValue t = ip ? ip->GetTime() : 0;
	if (levelMapLevel == SEL_EDGE)
	{
		const BOOL autoSpacing = pblock->GetInt(pb_edge_auto_spacing, t);
		levelMap->Enable(pb_edge_spacing, !autoSpacing);
		levelMap->Enable(pb_edge_overlap, autoSpacing);
	}
	else if (levelMapLevel == SEL_POLY)
	{
		const BOOL autoSpacing = pblock->GetInt(pb_poly_auto_spacing, t);
		levelMap->Enable(pb_poly_spacing_x, !autoSpacing);
		levelMap->Enable(pb_poly_spacing_y, !autoSpacing);
		levelMap->Enable(pb_poly_overlap_x, autoSpacing);
		levelMap->Enable(pb_poly_overlap_y, autoSpacing);
	}
}

//--- Edge rollout: Shared Properties ----------------------------------------

// Store the panel values on every selected edge
void RoofDesigner::SaveToSelectedEdges()
{
	if (!ip || selLevel != SEL_EDGE)
		return;

	const TimeValue t = ip->GetTime();
	theHold.Begin();

	EdgeProps p = PanelProps(t);
	p.node = SavedNodeIndex(pb_edge_nodes, pblock->GetINode(pb_edge_object, t));

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || !d->edgeSel.NumberSet())
			continue;
		theHold.Put(new EdgePropsRestore(this, d));
		const MNMesh* m = d->GetMesh();
		for (int e = 0; e < d->edgeSel.GetSize(); ++e)
			if (d->edgeSel[e])
			{
				EdgeProps& saved = d->edgeProps[e] = p;
				if (m && e < m->nume)
					SetSignature(*m, e, saved);
			}
	}
	nodes.DisposeTemporary();

	theHold.Accept(GetString(IDS_UNDO_SAVE_EDGES));
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
	UpdateLevelStatus();
	ip->RedrawViews(t);
}

// Remove saved settings from every selected edge
void RoofDesigner::RemoveFromSelectedEdges()
{
	if (!ip || selLevel != SEL_EDGE)
		return;

	theHold.Begin();

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || d->edgeProps.empty())
			continue;
		theHold.Put(new EdgePropsRestore(this, d));
		for (int e = 0; e < d->edgeSel.GetSize(); ++e)
			if (d->edgeSel[e])
				d->edgeProps.erase(e);
	}
	nodes.DisposeTemporary();

	theHold.Accept(GetString(IDS_UNDO_REMOVE_EDGES));
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
	UpdateLevelStatus();
	ip->RedrawViews(ip->GetTime());
}

// When the user selects an edge that has saved settings, show them in the panel
void RoofDesigner::LoadSelectedEdgeSettings()
{
	if (!ip || selLevel != SEL_EDGE)
		return;

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	const EdgeProps* found = nullptr;
	for (int i = 0; i < list.Count() && !found; ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		for (const auto& kv : d->edgeProps)
			if (kv.first < d->edgeSel.GetSize() && d->edgeSel[kv.first])
			{
				found = &kv.second;
				break;
			}
	}
	nodes.DisposeTemporary();
	if (!found)
		return;

	// Loading into the panel is part of selecting, not a separate undo step
	const TimeValue t = ip->GetTime();
	theHold.Suspend();
	pblock->SetValue(pb_edge_object, t, SavedNode(pb_edge_nodes, found->node));
	pblock->SetValue(pb_edge_spacing, t, found->spacing);
	pblock->SetValue(pb_edge_count, t, found->count);
	pblock->SetValue(pb_edge_trim, t, found->trim);
	pblock->SetValue(pb_edge_rot_x, t, found->rot[0]);
	pblock->SetValue(pb_edge_rot_y, t, found->rot[1]);
	pblock->SetValue(pb_edge_rot_z, t, found->rot[2]);
	pblock->SetValue(pb_edge_offset_x, t, found->offset[0]);
	pblock->SetValue(pb_edge_offset_y, t, found->offset[1]);
	pblock->SetValue(pb_edge_offset_z, t, found->offset[2]);
	pblock->SetValue(pb_edge_auto_spacing, t, found->autoSpacing);
	pblock->SetValue(pb_edge_overlap, t, found->overlap);
	pblock->SetValue(pb_edge_mtl_id, t, found->mtlID);
	theHold.Resume();
}

//--- Polygon rollout: Shared Properties -------------------------------------

// Store the panel values on every selected polygon
void RoofDesigner::SaveToSelectedPolys()
{
	if (!ip || selLevel != SEL_POLY)
		return;

	const TimeValue t = ip->GetTime();
	theHold.Begin();

	PolyProps p = PolyPanelProps(t);
	p.node = SavedNodeIndex(pb_poly_nodes, pblock->GetINode(pb_poly_object, t));

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || !d->faceSel.NumberSet())
			continue;
		theHold.Put(new PolyPropsRestore(this, d));
		const MNMesh* m = d->GetMesh();
		for (int f = 0; f < d->faceSel.GetSize(); ++f)
			if (d->faceSel[f])
			{
				PolyProps& saved = d->polyProps[f] = p;
				if (m && f < m->numf)
					SetSignature(*m, f, saved);
			}
	}
	nodes.DisposeTemporary();

	theHold.Accept(GetString(IDS_UNDO_SAVE_POLYS));
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
	UpdateLevelStatus();
	ip->RedrawViews(t);
}

// Remove saved settings from every selected polygon
void RoofDesigner::RemoveFromSelectedPolys()
{
	if (!ip || selLevel != SEL_POLY)
		return;

	theHold.Begin();

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || d->polyProps.empty())
			continue;
		theHold.Put(new PolyPropsRestore(this, d));
		for (int f = 0; f < d->faceSel.GetSize(); ++f)
			if (d->faceSel[f])
				d->polyProps.erase(f);
	}
	nodes.DisposeTemporary();

	theHold.Accept(GetString(IDS_UNDO_REMOVE_POLYS));
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR, REFMSG_CHANGE);
	UpdateLevelStatus();
	ip->RedrawViews(ip->GetTime());
}

// When the user selects a polygon that has saved settings, show them in the panel
void RoofDesigner::LoadSelectedPolySettings()
{
	if (!ip || selLevel != SEL_POLY)
		return;

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	const PolyProps* found = nullptr;
	for (int i = 0; i < list.Count() && !found; ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		for (const auto& kv : d->polyProps)
			if (kv.first < d->faceSel.GetSize() && d->faceSel[kv.first])
			{
				found = &kv.second;
				break;
			}
	}
	nodes.DisposeTemporary();
	if (!found)
		return;

	// Loading into the panel is part of selecting, not a separate undo step
	const TimeValue t = ip->GetTime();
	theHold.Suspend();
	pblock->SetValue(pb_poly_object, t, SavedNode(pb_poly_nodes, found->node));
	pblock->SetValue(pb_poly_spacing_x, t, found->spacing[0]);
	pblock->SetValue(pb_poly_spacing_y, t, found->spacing[1]);
	pblock->SetValue(pb_poly_stagger, t, found->stagger);
	pblock->SetValue(pb_poly_trim, t, found->trim);
	pblock->SetValue(pb_poly_rot_x, t, found->rot[0]);
	pblock->SetValue(pb_poly_rot_y, t, found->rot[1]);
	pblock->SetValue(pb_poly_rot_z, t, found->rot[2]);
	pblock->SetValue(pb_poly_offset_x, t, found->offset[0]);
	pblock->SetValue(pb_poly_offset_y, t, found->offset[1]);
	pblock->SetValue(pb_poly_offset_z, t, found->offset[2]);
	pblock->SetValue(pb_poly_auto_spacing, t, found->autoSpacing);
	pblock->SetValue(pb_poly_overlap_x, t, found->overlap[0]);
	pblock->SetValue(pb_poly_overlap_y, t, found->overlap[1]);
	pblock->SetValue(pb_poly_mtl_id, t, found->mtlID);
	theHold.Resume();
}

//--- Status line ------------------------------------------------------------

namespace
{
	// Selected count, how many of those have saved settings, and total saved
	template <class MapT>
	void CountSaved(const BitArray& sel, const MapT& saved, int& selected, int& savedSelected, int& total)
	{
		selected += sel.NumberSet();
		total += static_cast<int>(saved.size());
		for (const auto& kv : saved)
			if (kv.first < sel.GetSize() && sel[kv.first])
				++savedSelected;
	}
}

// "3 selected (1 saved), 12 saved" under the Shared Properties buttons
void RoofDesigner::UpdateLevelStatus()
{
	if (!ip || editMod != this || !levelMap || levelMapLevel == SEL_OBJECT)
		return;
	HWND hWnd = levelMap->GetHWnd();
	if (!hWnd)
		return;

	const bool edges = levelMapLevel == SEL_EDGE;
	int selected = 0, savedSelected = 0, saved = 0;
	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		if (edges) CountSaved(d->edgeSel, d->edgeProps, selected, savedSelected, saved);
		else       CountSaved(d->faceSel, d->polyProps, selected, savedSelected, saved);
	}
	nodes.DisposeTemporary();

	MSTR text;
	text.printf(_T("%d selected (%d saved), %d saved"), selected, savedSelected, saved);
	SetDlgItemText(hWnd, edges ? IDC_EDGE_STATUS : IDC_POLY_STATUS, text.data());
}

void RoofDesigner::DestroyLevelRollout()
{
	if (levelMap)
		DestroyCPParamMap2(levelMap);
	levelMap = nullptr;
	levelMapLevel = SEL_OBJECT;
}

void RoofDesigner::LocalDataChanged()
{
	// At the Edge / Polygon level the selection previews the panel values, so
	// a selection change can also change the geometry.
	PartID parts = PART_SELECT;
	if (selLevel != SEL_OBJECT)
		parts |= PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR;
	NotifyDependents(FOREVER, parts, REFMSG_CHANGE);
	UpdateLevelStatus();
}

//--- Hit testing and selection -----------------------------------------------

int RoofDesigner::HitTest(TimeValue t, INode* inode, int type, int crossing, int flags, IPoint2* p, ViewExp* vpt, ModContext* mc)
{
	if (!vpt || !vpt->IsAlive() || selLevel == SEL_OBJECT || !mc->localData)
		return 0;

	RoofDesignerData* d = static_cast<RoofDesignerData*>(mc->localData);
	MNMesh* mesh = d->GetMesh();
	if (!mesh)
		return 0;

	GraphicsWindow* gw = vpt->getGW();
	const int radius = static_cast<ViewExp22*>(vpt)->GetPickingSelectionRadius();

	HitRegion hr;
	MakeHitRegion(hr, type, crossing, radius, p);
	gw->setHitRegion(&hr);
	gw->setTransform(inode->GetObjectTM(t));
	const DWORD savedLimits = gw->getRndLimits();
	gw->setRndLimits((savedLimits | GW_PICK) & ~GW_ILLUM);
	gw->clearHitCode();

	DWORD hitFlags = flags;
	if (gw->getRndLimits() & GW_BACKCULL)
	{
		// Back faces can't be clicked, but open edges still can
		hitFlags |= SUBHIT_IGNOREOPENBACKFACE;
		// Region selection ignores back face culling
		if (hr.type != POINT_RGN)
			gw->setRndLimits(gw->getRndLimits() & ~GW_BACKCULL);
	}

	SubObjHitList hitList;
	int res = mesh->SubObjectHitTest(gw, gw->getMaterial(), &hr, hitFlags | kHitLevel[selLevel], hitList);

	for (const MeshSubHitRec& rec : hitList)
		vpt->LogHit(inode, mc, rec.dist, rec.index, nullptr);

	gw->setRndLimits(savedLimits);
	return res;
}

void RoofDesigner::SelectSubComponent(HitRecord* firstHit, BOOL selected, BOOL all, BOOL invert)
{
	if (selLevel == SEL_OBJECT || !ip)
		return;

	ip->ClearCurNamedSelSet();

	// Group hits per object, since one modifier can be shared by several objects
	Tab<RoofDesignerData*> touched;
	Tab<BitArray*> hits;

	for (HitRecord* hr = firstHit; hr; hr = hr->Next())
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(hr->modContext->localData);
		if (d && d->GetMesh())
		{
			int idx = -1;
			for (int i = 0; i < touched.Count(); ++i)
				if (touched[i] == d) { idx = i; break; }
			if (idx < 0)
			{
				d->SyncSizes();
				BitArray* ba = new BitArray(d->Sel(selLevel).GetSize());
				touched.Append(1, &d);
				hits.Append(1, &ba);
				idx = touched.Count() - 1;
			}
			if (static_cast<int>(hr->hitInfo) < hits[idx]->GetSize())
				hits[idx]->Set(hr->hitInfo);
		}
		if (!all)
			break;
	}

	for (int i = 0; i < touched.Count(); ++i)
	{
		RoofDesignerData* d = touched[i];
		if (theHold.Holding())
			theHold.Put(new SelectRestore(this, d, selLevel));

		BitArray& sel = d->Sel(selLevel);
		if (invert)        sel ^= *hits[i];
		else if (selected) sel |= *hits[i];
		else               sel &= ~(*hits[i]);

		delete hits[i];
	}

	if (selLevel == SEL_EDGE)
		LoadSelectedEdgeSettings();
	else if (selLevel == SEL_POLY)
		LoadSelectedPolySettings();
	LocalDataChanged();
}

void RoofDesigner::ClearSelection(int level)
{
	if (!ip || level == SEL_OBJECT)
		return;

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || !d->Sel(level).NumberSet())
			continue;
		if (theHold.Holding() && !d->held)
			theHold.Put(new SelectRestore(this, d, level));
		d->Sel(level).ClearAll();
	}
	nodes.DisposeTemporary();
	LocalDataChanged();
}

void RoofDesigner::SelectAll(int level)
{
	if (!ip || level == SEL_OBJECT)
		return;

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		if (theHold.Holding() && !d->held)
			theHold.Put(new SelectRestore(this, d, level));
		d->SyncSizes();
		d->Sel(level).SetAll();
	}
	nodes.DisposeTemporary();
	LocalDataChanged();
}

void RoofDesigner::InvertSelection(int level)
{
	if (!ip || level == SEL_OBJECT)
		return;

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		if (theHold.Holding() && !d->held)
			theHold.Put(new SelectRestore(this, d, level));
		d->SyncSizes();
		d->Sel(level) = ~d->Sel(level);
	}
	nodes.DisposeTemporary();
	LocalDataChanged();
}

//--- Viewport display --------------------------------------------------------

// With "Show End Result" on, the viewport shows the top of the stack, so we
// draw this modifier's input as a wire cage with our selection highlighted.
int RoofDesigner::Display(TimeValue t, INode* inode, ViewExp* vpt, int /*flags*/, ModContext* mc)
{
	if (!vpt || !vpt->IsAlive() || !ip || !ip->GetShowEndResult() || selLevel == SEL_OBJECT || !mc->localData)
		return 0;

	RoofDesignerData* d = static_cast<RoofDesignerData*>(mc->localData);
	MNMesh* mesh = d->GetMesh();
	if (!mesh)
		return 0;
	d->SyncSizes();

	GraphicsWindow* gw = vpt->getGW();
	const DWORD savedLimits = gw->getRndLimits();
	gw->setRndLimits(savedLimits & ~GW_ILLUM);
	gw->setTransform(inode->GetObjectTM(t));

	const Point3 colGiz = GetUIColor(COLOR_GIZMOS);
	const Point3 colSel = GetUIColor(COLOR_SEL_GIZMOS);

	Point3 rp[3];
	gw->startSegments();
	for (int i = 0; i < mesh->nume; ++i)
	{
		const MNEdge& e = mesh->e[i];
		if (e.GetFlag(MN_DEAD | MN_HIDDEN | MN_EDGE_INVIS))
			continue;

		bool isSel = false;
		if (selLevel == SEL_EDGE)
			isSel = d->edgeSel[i] != 0;
		else
			isSel = d->faceSel[e.f1] || (e.f2 > -1 && d->faceSel[e.f2]);

		gw->setColor(LINE_COLOR, isSel ? colSel : colGiz);
		rp[0] = mesh->v[e.v1].p;
		rp[1] = mesh->v[e.v2].p;
		gw->segment(rp, 1);
	}
	gw->endSegments();

	gw->setRndLimits(savedLimits);
	return 0;
}

void RoofDesigner::GetWorldBoundBox(TimeValue t, INode* inode, ViewExp* /*vpt*/, Box3& box, ModContext* mc)
{
	if (!ip || !ip->GetShowEndResult() || selLevel == SEL_OBJECT || !mc->localData)
		return;
	MNMesh* mesh = static_cast<RoofDesignerData*>(mc->localData)->GetMesh();
	if (!mesh)
		return;
	Matrix3 tm = inode->GetObjectTM(t);
	box = mesh->getBoundingBox(&tm);
}

// Center of the selected edges/polygons, in object space
bool RoofDesigner::SelectionCenter(ModContext* mc, Point3& center)
{
	if (!mc->localData || selLevel == SEL_OBJECT)
		return false;
	RoofDesignerData* d = static_cast<RoofDesignerData*>(mc->localData);
	MNMesh* mesh = d->GetMesh();
	if (!mesh)
		return false;
	d->SyncSizes();

	Box3 box;
	if (selLevel == SEL_EDGE)
	{
		for (int i = 0; i < mesh->nume; ++i)
			if (d->edgeSel[i])
			{
				box += mesh->v[mesh->e[i].v1].p;
				box += mesh->v[mesh->e[i].v2].p;
			}
	}
	else
	{
		for (int i = 0; i < mesh->numf; ++i)
			if (d->faceSel[i])
				for (int c = 0; c < mesh->f[i].deg; ++c)
					box += mesh->v[mesh->f[i].vtx[c]].p;
	}
	if (box.IsEmpty())
		return false;
	center = box.Center();
	return true;
}

void RoofDesigner::GetSubObjectCenters(SubObjAxisCallback* cb, TimeValue t, INode* node, ModContext* mc)
{
	Point3 c;
	if (SelectionCenter(mc, c))
		cb->Center(c * node->GetObjectTM(t), 0);
}

void RoofDesigner::GetSubObjectTMs(SubObjAxisCallback* cb, TimeValue t, INode* node, ModContext* mc)
{
	Point3 c;
	if (SelectionCenter(mc, c))
	{
		Matrix3 tm; // identity
		tm.SetTrans(c * node->GetObjectTM(t));
		cb->TM(tm, 0);
	}
}

//--- References, cloning -----------------------------------------------------

RefTargetHandle RoofDesigner::Clone(RemapDir& remap)
{
	RoofDesigner* newmod = new RoofDesigner();
	newmod->selLevel = selLevel;
	newmod->ReplaceReference(PBLOCK_REF, remap.CloneRef(pblock));
	BaseClone(this, newmod, remap);
	return newmod;
}

RefResult RoofDesigner::NotifyRefChanged(const Interval& /*changeInt*/, RefTargetHandle hTarget, PartID& /*partID*/, RefMessage message, BOOL /*propagate*/)
{
	if (message == REFMSG_TARGET_DELETED && hTarget == pblock)
		pblock = nullptr;
	else if (message == REFMSG_CHANGE && hTarget == pblock)
		UpdateLevelControls(); // e.g. Auto Spacing switched

	return REF_SUCCEED;
}

//--- Save / Load -------------------------------------------------------------

IOResult RoofDesigner::Save(ISave* isave)
{
	IOResult res = Modifier::Save(isave);
	if (res != IO_OK)
		return res;

	ULONG nb;
	isave->BeginChunk(SELLEVEL_CHUNK);
	isave->Write(&selLevel, sizeof(selLevel), &nb);
	isave->EndChunk();
	return IO_OK;
}

IOResult RoofDesigner::Load(ILoad* iload)
{
	IOResult res = Modifier::Load(iload);
	if (res != IO_OK)
		return res;

	ULONG nb;
	while (IO_OK == (res = iload->OpenChunk()))
	{
		if (iload->CurChunkID() == SELLEVEL_CHUNK)
			res = iload->Read(&selLevel, sizeof(selLevel), &nb);
		iload->CloseChunk();
		if (res != IO_OK)
			return res;
	}
	if (selLevel < SEL_OBJECT || selLevel > SEL_POLY)
		selLevel = SEL_OBJECT;
	return IO_OK;
}

IOResult RoofDesigner::SaveLocalData(ISave* isave, LocalModData* ld)
{
	RoofDesignerData* d = static_cast<RoofDesignerData*>(ld);

	isave->BeginChunk(EDGESEL_CHUNK);
	d->edgeSel.Save(isave);
	isave->EndChunk();

	isave->BeginChunk(FACESEL_CHUNK);
	d->faceSel.Save(isave);
	isave->EndChunk();

	// Per-edge settings (v5): number of records, then for each:
	// edge, node, spacing, count, trim, rot[3], offset[3], autoSpacing, overlap,
	// mtlID, hasSig, sig[2]
	if (!d->edgeProps.empty())
	{
		ULONG nb;
		isave->BeginChunk(EDGEPROPS_V5_CHUNK);
		int records = static_cast<int>(d->edgeProps.size());
		isave->Write(&records, sizeof(records), &nb);
		for (const auto& kv : d->edgeProps)
		{
			int edge = kv.first;
			const EdgeProps& p = kv.second;
			isave->Write(&edge, sizeof(edge), &nb);
			isave->Write(&p.node, sizeof(p.node), &nb);
			isave->Write(&p.spacing, sizeof(p.spacing), &nb);
			isave->Write(&p.count, sizeof(p.count), &nb);
			isave->Write(&p.trim, sizeof(p.trim), &nb);
			isave->Write(p.rot, sizeof(p.rot), &nb);
			isave->Write(p.offset, sizeof(p.offset), &nb);
			isave->Write(&p.autoSpacing, sizeof(p.autoSpacing), &nb);
			isave->Write(&p.overlap, sizeof(p.overlap), &nb);
			isave->Write(&p.mtlID, sizeof(p.mtlID), &nb);
			isave->Write(&p.hasSig, sizeof(p.hasSig), &nb);
			isave->Write(p.sig, sizeof(p.sig), &nb);
		}
		isave->EndChunk();
	}

	// Per-polygon settings (v3): number of records, then for each:
	// face, node, spacing[2], stagger, trim, rot[3], offset[3], autoSpacing, overlap[2],
	// mtlID, hasSig, sigCenter, sigDeg
	if (!d->polyProps.empty())
	{
		ULONG nb;
		isave->BeginChunk(POLYPROPS_V3_CHUNK);
		int records = static_cast<int>(d->polyProps.size());
		isave->Write(&records, sizeof(records), &nb);
		for (const auto& kv : d->polyProps)
		{
			int face = kv.first;
			const PolyProps& p = kv.second;
			isave->Write(&face, sizeof(face), &nb);
			isave->Write(&p.node, sizeof(p.node), &nb);
			isave->Write(p.spacing, sizeof(p.spacing), &nb);
			isave->Write(&p.stagger, sizeof(p.stagger), &nb);
			isave->Write(&p.trim, sizeof(p.trim), &nb);
			isave->Write(p.rot, sizeof(p.rot), &nb);
			isave->Write(p.offset, sizeof(p.offset), &nb);
			isave->Write(&p.autoSpacing, sizeof(p.autoSpacing), &nb);
			isave->Write(p.overlap, sizeof(p.overlap), &nb);
			isave->Write(&p.mtlID, sizeof(p.mtlID), &nb);
			isave->Write(&p.hasSig, sizeof(p.hasSig), &nb);
			isave->Write(&p.sigCenter, sizeof(p.sigCenter), &nb);
			isave->Write(&p.sigDeg, sizeof(p.sigDeg), &nb);
		}
		isave->EndChunk();
	}

	return IO_OK;
}

// version: 1 = no auto spacing, 2 = adds auto spacing and overlap,
// 3 = adds material ID and position.
// Fields an older version lacks keep their defaults (auto spacing off, no position).
static IOResult LoadPolyProps(ILoad* iload, PolyPropsMap& props, int version)
{
	const bool hasAuto = version >= 2;
	const bool hasSig = version >= 3;
	ULONG nb;
	int records = 0;
	IOResult res = iload->Read(&records, sizeof(records), &nb);
	for (int i = 0; i < records && res == IO_OK; ++i)
	{
		int face = 0;
		PolyProps p;
		res = iload->Read(&face, sizeof(face), &nb);
		if (res == IO_OK) res = iload->Read(&p.node, sizeof(p.node), &nb);
		if (res == IO_OK) res = iload->Read(p.spacing, sizeof(p.spacing), &nb);
		if (res == IO_OK) res = iload->Read(&p.stagger, sizeof(p.stagger), &nb);
		if (res == IO_OK) res = iload->Read(&p.trim, sizeof(p.trim), &nb);
		if (res == IO_OK) res = iload->Read(p.rot, sizeof(p.rot), &nb);
		if (res == IO_OK) res = iload->Read(p.offset, sizeof(p.offset), &nb);
		if (res == IO_OK && hasAuto) res = iload->Read(&p.autoSpacing, sizeof(p.autoSpacing), &nb);
		if (res == IO_OK && hasAuto) res = iload->Read(p.overlap, sizeof(p.overlap), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.mtlID, sizeof(p.mtlID), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.hasSig, sizeof(p.hasSig), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.sigCenter, sizeof(p.sigCenter), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.sigDeg, sizeof(p.sigDeg), &nb);
		if (res == IO_OK) props[face] = p;
	}
	return res;
}

// version: 1 = no count/trim, 2 = adds count, 3 = adds trim, 4 = adds auto spacing,
// 5 = adds material ID and position.
// Fields an older version lacks keep their defaults (count 0 = fit, trim off, auto off).
static IOResult LoadEdgeProps(ILoad* iload, EdgePropsMap& props, int version)
{
	const bool hasSig = version >= 5;
	const bool hasCount = version >= 2;
	const bool hasTrim = version >= 3;
	const bool hasAuto = version >= 4;
	ULONG nb;
	int records = 0;
	IOResult res = iload->Read(&records, sizeof(records), &nb);
	for (int i = 0; i < records && res == IO_OK; ++i)
	{
		int edge = 0;
		EdgeProps p;
		res = iload->Read(&edge, sizeof(edge), &nb);
		if (res == IO_OK) res = iload->Read(&p.node, sizeof(p.node), &nb);
		if (res == IO_OK) res = iload->Read(&p.spacing, sizeof(p.spacing), &nb);
		if (res == IO_OK && hasCount) res = iload->Read(&p.count, sizeof(p.count), &nb);
		if (res == IO_OK && hasTrim) res = iload->Read(&p.trim, sizeof(p.trim), &nb);
		if (res == IO_OK) res = iload->Read(p.rot, sizeof(p.rot), &nb);
		if (res == IO_OK) res = iload->Read(p.offset, sizeof(p.offset), &nb);
		if (res == IO_OK && hasAuto) res = iload->Read(&p.autoSpacing, sizeof(p.autoSpacing), &nb);
		if (res == IO_OK && hasAuto) res = iload->Read(&p.overlap, sizeof(p.overlap), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.mtlID, sizeof(p.mtlID), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(&p.hasSig, sizeof(p.hasSig), &nb);
		if (res == IO_OK && hasSig) res = iload->Read(p.sig, sizeof(p.sig), &nb);
		if (res == IO_OK) props[edge] = p;
	}
	return res;
}

IOResult RoofDesigner::LoadLocalData(ILoad* iload, LocalModData** pld)
{
	RoofDesignerData* d = new RoofDesignerData;
	*pld = d;

	IOResult res;
	while (IO_OK == (res = iload->OpenChunk()))
	{
		switch (iload->CurChunkID())
		{
		case EDGESEL_CHUNK: res = d->edgeSel.Load(iload); break;
		case FACESEL_CHUNK: res = d->faceSel.Load(iload); break;
		case EDGEPROPS_CHUNK:    res = LoadEdgeProps(iload, d->edgeProps, 1); break;
		case EDGEPROPS_V2_CHUNK: res = LoadEdgeProps(iload, d->edgeProps, 2); break;
		case EDGEPROPS_V3_CHUNK: res = LoadEdgeProps(iload, d->edgeProps, 3); break;
		case EDGEPROPS_V4_CHUNK: res = LoadEdgeProps(iload, d->edgeProps, 4); break;
		case EDGEPROPS_V5_CHUNK: res = LoadEdgeProps(iload, d->edgeProps, 5); break;
		case POLYPROPS_CHUNK:    res = LoadPolyProps(iload, d->polyProps, 1); break;
		case POLYPROPS_V2_CHUNK: res = LoadPolyProps(iload, d->polyProps, 2); break;
		case POLYPROPS_V3_CHUNK: res = LoadPolyProps(iload, d->polyProps, 3); break;
		}
		iload->CloseChunk();
		if (res != IO_OK)
			return res;
	}
	return IO_OK;
}
