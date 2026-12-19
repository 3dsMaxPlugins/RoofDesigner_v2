//**************************************************************************/
// DESCRIPTION: Admonte Roof Designer modifier.
//              Converts the input to Editable Poly and provides Edge and
//              Polygon sub-object selection. The selection is passed up the
//              stack; the geometry itself is not changed yet.
//**************************************************************************/

#include "RoofDesigner.h"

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

// Modifier stack icons (same ones Editable Poly uses)
static GenSubObjType SOT_Edge(_T("Edge"), _T("CommandPanel/Modify/ModifierStack/EdgeStack"), 0);
static GenSubObjType SOT_Poly(_T("Polygon"), _T("CommandPanel/Modify/ModifierStack/PloygonStack"), 0);

ClassDesc2* GetRoofDesignerDesc();

//=============================================================================
// Per-object data: the selection for one object the modifier is applied to
//=============================================================================

class RoofDesignerData : public LocalModData
{
public:
	BitArray edgeSel;
	BitArray faceSel;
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
	ChannelMask ChannelsUsed() override { return GEOM_CHANNEL | TOPO_CHANNEL; }
	// PolyObjects have no separate selection channel: edge/face selection lives in TOPO_CHANNEL
	ChannelMask ChannelsChanged() override { return SELECT_CHANNEL | SUBSEL_TYPE_CHANNEL | GEOM_CHANNEL | TOPO_CHANNEL; }
	Class_ID InputType() override { return polyObjectClassID; }
	void ModifyObject(TimeValue t, ModContext& mc, ObjectState* os, INode* node) override;
	void NotifyInputChanged(const Interval& changeInt, PartID partID, RefMessage message, ModContext* mc) override;
	Interval LocalValidity(TimeValue t) override;
	BOOL DependOnTopology(ModContext& /*mc*/) override { return TRUE; }

	// From BaseObject
	BOOL ChangeTopology() override { return FALSE; }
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

// One parameter block, split over several rollouts (maps).
// Only map_main is created automatically; the Edge and Polygon rollouts are
// created and destroyed by UpdateLevelRollout() as the sub-object level changes.
static ParamBlockDesc2 roofdesigner_param_blk(
	roofdesigner_params, _T("params"), 0, GetRoofDesignerDesc(),
	P_AUTO_CONSTRUCT + P_AUTO_UI + P_MULTIMAP, PBLOCK_REF,
	// automatic rollouts
	1,
	map_main, IDD_PANEL, IDS_PARAMS, 0, 0, nullptr,
	// params go here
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

Interval RoofDesigner::LocalValidity(TimeValue /*t*/)
{
	// While being edited, NEVER forces a cache to be built below this modifier.
	if (TestAFlag(A_MOD_BEING_EDITED))
		return NEVER;

	return FOREVER;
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

	pobj->SetChannelValidity(SELECT_CHAN_NUM, pobj->ChannelValidity(t, SELECT_CHAN_NUM));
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

	TimeValue t = iop->GetTime();
	ClearAFlag(A_MOD_BEING_EDITED);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_END_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_OFF);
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
	NotifyDependents(FOREVER, PART_SELECT | PART_DISPLAY | PART_SUBSEL_TYPE, REFMSG_CHANGE);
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

	levelMap = CreateCPParamMap2(r.mapID, pblock, ip, hInstance,
		MAKEINTRESOURCE(r.dialogID), GetString(r.titleID), 0);
	levelMapLevel = selLevel;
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
	NotifyDependents(FOREVER, PART_SELECT, REFMSG_CHANGE);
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

	return IO_OK;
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
		}
		iload->CloseChunk();
		if (res != IO_OK)
			return res;
	}
	return IO_OK;
}
