//**************************************************************************/
// DESCRIPTION: Admonte Roof Designer modifier.
//              Converts the input to Editable Poly and provides Edge and
//              Polygon sub-object selection. The selection is passed up the
//              stack.
//              Edge level: an object can be distributed along edges, with
//              spacing, rotation and offset saved per edge.
//**************************************************************************/

#include "RoofDesigner.h"
#include <map>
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
};

using EdgePropsMap = std::map<int, EdgeProps>; // edge index -> settings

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
	BOOL held = FALSE;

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

//=============================================================================
// Modifier
//=============================================================================

class RoofDesigner : public Modifier
{
public:
	RoofDesigner();
	~RoofDesigner() override = default;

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
	void UpdateEdgeStatus();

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
	void DestroyLevelRollout();

	// Edge distribution helpers
	EdgeProps PanelProps(TimeValue t);
	INode* EdgeNode(int index);
	int EdgeNodeIndex(INode* node);
	void LoadSelectedEdgeSettings();
	void DistributeAlongEdges(TimeValue t, MNMesh& mesh, RoofDesignerData* d);
	bool PropsForEdge(int ei, RoofDesignerData* d, bool preview, const EdgeProps& panel, INode* panelNode,
		const EdgeProps*& props, INode*& node);
	Interval NodesValidity(TimeValue t);

	IParamBlock2* pblock = nullptr; // Ref 0

	// Valid only while the modifier is open in the Modify panel
	static IObjParam* ip;
	static RoofDesigner* editMod;
	static SelectModBoxCMode* selectMode;
	static IParamMap2* levelMap;     // Edge or Polygon rollout currently shown
	static int levelMapLevel;        // SelLevel that levelMap belongs to
};

IObjParam* RoofDesigner::ip = nullptr;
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

// Undo / redo of saving or removing per-edge settings
class EdgePropsRestore : public RestoreObj
{
public:
	EdgePropsRestore(RoofDesigner* m, RoofDesignerData* data)
		: mod(m), d(data), before(data->edgeProps) {}

	void Restore(int isUndo) override
	{
		if (isUndo) after = d->edgeProps;
		d->edgeProps = before;
		Changed();
	}
	void Redo() override
	{
		d->edgeProps = after;
		Changed();
	}
	int Size() override { return sizeof(*this); }
	MSTR Description() override { return MSTR(_T("Roof Designer edge properties")); }

private:
	void Changed()
	{
		mod->NotifyDependents(FOREVER, PART_GEOM | PART_TOPO, REFMSG_CHANGE);
		mod->UpdateEdgeStatus();
	}

	RoofDesigner* mod;
	RoofDesignerData* d;
	EdgePropsMap before, after;
};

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
class EdgeObjectValidator : public PBValidator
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
static EdgeObjectValidator edgeObjectValidator;

// Handles the Edge rollout buttons
class EdgeDlgProc : public ParamMap2UserDlgProc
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
			}
		}
		return FALSE;
	}
	void DeleteThis() override {}
};
static EdgeDlgProc edgeDlgProc;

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
		p_validator, &edgeObjectValidator,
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

RoofDesigner::RoofDesigner()
{
	GetRoofDesignerDesc()->MakeAutoParamBlocks(this);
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
	return valid;
}

void RoofDesigner::ModifyObject(TimeValue t, ModContext& mc, ObjectState* os, INode* /*node*/)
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

	// Add copies of the edge objects. Appended after the roof, so roof edge and
	// face indices (and the selection above) stay valid.
	DistributeAlongEdges(t, mesh, d);

	pobj->SetChannelValidity(SELECT_CHAN_NUM, pobj->ChannelValidity(t, SELECT_CHAN_NUM));
	const Interval nodesValid = NodesValidity(t);
	pobj->UpdateValidity(GEOM_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(TOPO_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(TEXMAP_CHAN_NUM, nodesValid);
	pobj->UpdateValidity(VERT_COLOR_CHAN_NUM, nodesValid);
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
	return p;
}

INode* RoofDesigner::EdgeNode(int index)
{
	if (!pblock || index < 0 || index >= pblock->Count(pb_edge_nodes))
		return nullptr;
	return pblock->GetINode(pb_edge_nodes, 0, index);
}

// Index of node in pb_edge_nodes, adding it if needed
int RoofDesigner::EdgeNodeIndex(INode* node)
{
	if (!node)
		return -1;
	const int count = pblock->Count(pb_edge_nodes);
	for (int i = 0; i < count; ++i)
		if (pblock->GetINode(pb_edge_nodes, 0, i) == node)
			return i;
	pblock->Append(pb_edge_nodes, 1, &node);
	return count;
}

namespace
{
	// The picked object's mesh in its pivot space, ready to be copied
	bool GetSourceMesh(INode* node, TimeValue t, const MNMesh& roof, MNMesh& out)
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

		// Object offset (pivot -> geometry), so copies sit on the edge by their pivot
		Matrix3 objOffset = node->GetObjectTM(t) * Inverse(node->GetNodeTM(t));
		out.Transform(objOffset);

		// Don't carry the source's selection into the roof
		out.ClearVFlags(MN_SEL);
		out.ClearEFlags(MN_SEL);
		out.ClearFFlags(MN_SEL);

		// Appending a mesh without a map channel the roof has would drop that
		// channel from the roof, so give the copy every channel the roof uses.
		if (out.MNum() < roof.MNum())
			out.SetMapNum(roof.MNum());
		for (int mp = -NUM_HIDDENMAPS; mp < roof.MNum(); ++mp)
		{
			const MNMap* rm = roof.M(mp);
			const MNMap* om = out.M(mp);
			if (rm && !rm->GetFlag(MN_DEAD) && (!om || om->GetFlag(MN_DEAD)))
				out.InitMap(mp);
		}
		return out.numv > 0;
	}

	// Converts each picked object to a mesh once per evaluation
	class SourceMeshCache
	{
	public:
		SourceMeshCache(TimeValue t, const MNMesh& roof) : t(t), roof(roof) {}

		// nullptr if the object can't be used (not geometry, empty, ...)
		const MNMesh* Get(INode* node)
		{
			auto it = meshes.find(node);
			if (it == meshes.end())
			{
				MNMesh m;
				if (!GetSourceMesh(node, t, roof, m))
					m.Clear();
				it = meshes.emplace(node, std::move(m)).first;
			}
			return it->second.numv > 0 ? &it->second : nullptr;
		}

	private:
		TimeValue t;
		const MNMesh& roof;
		std::map<INode*, MNMesh> meshes;
	};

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

	// Rotation around the copy's pivot, then offset; both in edge space
	Matrix3 CopyLocalTM(const EdgeProps& p)
	{
		Matrix3 tm; // identity
		tm.RotateX(p.rot[0]);
		tm.RotateY(p.rot[1]);
		tm.RotateZ(p.rot[2]);
		tm.Translate(Point3(p.offset[0], p.offset[1], p.offset[2]));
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

	// Cut a copy (given in edge space, edge from x = 0 to x = length) at the edge
	// ends and cap the holes the cut leaves. Only the new holes are capped:
	// borders the object already had stay open.
	// Returns false if nothing of the copy is left on the edge.
	bool CutAndCapToEdge(MNMesh& m, float length)
	{
		const float tol = 1e-3f;
		const Box3 box = m.getBoundingBox();
		if (box.pmax.x <= tol || box.pmin.x >= length - tol)
			return false; // entirely beyond one end

		const bool cutStart = box.pmin.x < -tol;
		const bool cutEnd = box.pmax.x > length + tol;
		if (!cutStart && !cutEnd)
			return true; // fits; nothing to cut

		// Slice only splits faces along the planes (as Edit Poly uses it); the
		// faces beyond the edge ends are then deleted here.
		if (cutEnd)
		{
			Point3 n(1.0f, 0.0f, 0.0f);
			m.Slice(n, length, MNEPS, false, false);
		}
		if (cutStart)
		{
			Point3 n(-1.0f, 0.0f, 0.0f);
			m.Slice(n, 0.0f, MNEPS, false, false);
		}
		// Mark the faces beyond the ends (face selection is free: it was cleared
		// in GetSourceMesh) and delete them with their edges and vertices.
		m.ClearFFlags(MN_SEL);
		for (int fi = 0; fi < m.numf; ++fi)
		{
			MNFace& f = m.f[fi];
			if (f.GetFlag(MN_DEAD) || f.deg == 0)
				continue;
			// After slicing, a face lies wholly on one side: its centre tells which
			float cx = 0.0f;
			for (int c = 0; c < f.deg; ++c)
				cx += m.v[f.vtx[c]].p.x;
			cx /= f.deg;
			if ((cutStart && cx < 0.0f) || (cutEnd && cx > length))
				f.SetFlag(MN_SEL);
		}
		m.DeleteFlaggedFaces(MN_SEL);
		m.CollapseDeadStructs();
		RemoveUnusedVerts(m);
		if (m.numf == 0)
			return false;

		// Cap only the borders lying on the cut planes
		m.ClearVFlags(MN_SEL);
		for (int i = 0; i < m.numv; ++i)
		{
			const float x = m.v[i].p.x;
			if ((cutStart && fabsf(x) < tol) || (cutEnd && fabsf(x - length) < tol))
				m.v[i].SetFlag(MN_SEL);
		}
		MNMeshBorder border;
		m.GetBorderFromSelectedVerts(border);
		m.FillInBorders(&border);

		m.ClearVFlags(MN_SEL);
		m.ClearEFlags(MN_SEL);
		m.ClearFFlags(MN_SEL);
		m.CollapseDeadStructs();
		return m.numf > 0;
	}

	// Edge frame: X along the edge, Z up from the roof surface, Y sideways,
	// origin at the edge start
	bool EdgeFrame(MNMesh& mesh, int ei, Matrix3& frame, float& length)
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
			z = (fabsf(x.z) < 0.999f) ? Point3(0, 0, 1) : Point3(0, 1, 0);

		Point3 y = Normalize(CrossProd(z, x));
		z = CrossProd(x, y);

		frame.SetRow(0, x);
		frame.SetRow(1, y);
		frame.SetRow(2, z);
		frame.SetRow(3, p1);
		return true;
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
		node = EdgeNode(props->node);
	}
	return node != nullptr;
}

void RoofDesigner::DistributeAlongEdges(TimeValue t, MNMesh& mesh, RoofDesignerData* d)
{
	if (!pblock)
		return;

	// While editing at the Edge level, selected edges preview the panel values
	const bool preview = ip && editMod == this && selLevel == SEL_EDGE;
	const EdgeProps panel = PanelProps(t);
	INode* panelNode = preview ? pblock->GetINode(pb_edge_object, t) : nullptr;

	SourceMeshCache sources(t, mesh);
	MNMesh added;
	bool any = false;

	const int roofEdges = mesh.nume; // copies are appended later, so this stays the roof's count
	for (int ei = 0; ei < roofEdges; ++ei)
	{
		if (mesh.e[ei].GetFlag(MN_DEAD))
			continue;

		const EdgeProps* props = nullptr;
		INode* node = nullptr;
		if (!PropsForEdge(ei, d, preview, panel, panelNode, props, node))
			continue;

		const MNMesh* src = sources.Get(node);
		Matrix3 frame;
		float length;
		if (!src || !EdgeFrame(mesh, ei, frame, length))
			continue;

		const Matrix3 local = CopyLocalTM(*props);
		for (float pos : CopyPositions(length, props->spacing, props->count))
		{
			Matrix3 place = local;
			place.Translate(Point3(pos, 0.0f, 0.0f));

			MNMesh copy(*src);
			copy.Transform(place); // edge space
			if (props->trim && !CutAndCapToEdge(copy, length))
				continue;
			copy.Transform(frame); // onto the roof
			if (any) added += copy;
			else { added = copy; any = true; }
		}
	}

	if (any)
	{
		mesh += added;
		if (!mesh.GetFlag(MN_MESH_FILLED_IN))
			mesh.FillInMesh();
	}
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
	edgeDlgProc.mod = nullptr;

	TimeValue t = iop->GetTime();
	ClearAFlag(A_MOD_BEING_EDITED);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_END_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_OFF);

	// The Edge-level preview only exists while editing; drop it
	if (selLevel == SEL_EDGE)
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
	// Entering/leaving the Edge level turns the preview on/off, so geometry changes too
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

	ParamMap2UserDlgProc* proc = nullptr;
	if (selLevel == SEL_EDGE)
	{
		edgeDlgProc.mod = this;
		proc = &edgeDlgProc;
	}

	levelMap = CreateCPParamMap2(r.mapID, pblock, ip, hInstance,
		MAKEINTRESOURCE(r.dialogID), GetString(r.titleID), 0, proc);
	levelMapLevel = selLevel;

	UpdateEdgeStatus();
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
	p.node = EdgeNodeIndex(pblock->GetINode(pb_edge_object, t));

	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d || !d->edgeSel.NumberSet())
			continue;
		theHold.Put(new EdgePropsRestore(this, d));
		for (int e = 0; e < d->edgeSel.GetSize(); ++e)
			if (d->edgeSel[e])
				d->edgeProps[e] = p;
	}
	nodes.DisposeTemporary();

	theHold.Accept(GetString(IDS_UNDO_SAVE_EDGES));
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO, REFMSG_CHANGE);
	UpdateEdgeStatus();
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
	NotifyDependents(FOREVER, PART_GEOM | PART_TOPO, REFMSG_CHANGE);
	UpdateEdgeStatus();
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
	pblock->SetValue(pb_edge_object, t, EdgeNode(found->node));
	pblock->SetValue(pb_edge_spacing, t, found->spacing);
	pblock->SetValue(pb_edge_count, t, found->count);
	pblock->SetValue(pb_edge_trim, t, found->trim);
	pblock->SetValue(pb_edge_rot_x, t, found->rot[0]);
	pblock->SetValue(pb_edge_rot_y, t, found->rot[1]);
	pblock->SetValue(pb_edge_rot_z, t, found->rot[2]);
	pblock->SetValue(pb_edge_offset_x, t, found->offset[0]);
	pblock->SetValue(pb_edge_offset_y, t, found->offset[1]);
	pblock->SetValue(pb_edge_offset_z, t, found->offset[2]);
	theHold.Resume();
}

// "Selected: N   Saved: M" under the Shared Properties buttons
void RoofDesigner::UpdateEdgeStatus()
{
	if (!ip || editMod != this || !levelMap || levelMapLevel != SEL_EDGE)
		return;
	HWND hWnd = levelMap->GetHWnd();
	if (!hWnd)
		return;

	int selected = 0, savedSelected = 0, saved = 0;
	ModContextList list;
	INodeTab nodes;
	ip->GetModContexts(list, nodes);
	for (int i = 0; i < list.Count(); ++i)
	{
		RoofDesignerData* d = static_cast<RoofDesignerData*>(list[i]->localData);
		if (!d)
			continue;
		selected += d->edgeSel.NumberSet();
		saved += static_cast<int>(d->edgeProps.size());
		for (const auto& kv : d->edgeProps)
			if (kv.first < d->edgeSel.GetSize() && d->edgeSel[kv.first])
				++savedSelected;
	}
	nodes.DisposeTemporary();

	MSTR text;
	// e.g. "3 selected (1 saved), 12 saved"
	text.printf(_T("%d selected (%d saved), %d saved"), selected, savedSelected, saved);
	SetDlgItemText(hWnd, IDC_EDGE_STATUS, text.data());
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
	// At the Edge level the selected edges preview the panel values, so a
	// selection change can also change the geometry.
	PartID parts = PART_SELECT;
	if (selLevel == SEL_EDGE)
		parts |= PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR;
	NotifyDependents(FOREVER, parts, REFMSG_CHANGE);
	UpdateEdgeStatus();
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

	// Per-edge settings (v3): number of records, then for each:
	// edge, node, spacing, count, trim, rot[3], offset[3]
	if (!d->edgeProps.empty())
	{
		ULONG nb;
		isave->BeginChunk(EDGEPROPS_V3_CHUNK);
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
		}
		isave->EndChunk();
	}

	return IO_OK;
}

// version: 1 = no count/trim, 2 = adds count, 3 = adds trim.
// Fields an older version lacks keep their defaults (count 0 = fit, trim off).
static IOResult LoadEdgeProps(ILoad* iload, EdgePropsMap& props, int version)
{
	const bool hasCount = version >= 2;
	const bool hasTrim = version >= 3;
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
		}
		iload->CloseChunk();
		if (res != IO_OK)
			return res;
	}
	return IO_OK;
}
