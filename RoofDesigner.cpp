//**************************************************************************/
// DESCRIPTION: RoofDesigner - empty object space modifier.
//              Passes the incoming object up the stack unchanged.
//**************************************************************************/

#include "RoofDesigner.h"

#define RoofDesigner_CLASS_ID Class_ID(0x61f2c9cc, 0x18fdb2ed)

#define PBLOCK_REF 0

ClassDesc2* GetRoofDesignerDesc();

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
	ChannelMask ChannelsChanged() override { return GEOM_CHANNEL; }
	Class_ID InputType() override { return defObjectClassID; }
	void ModifyObject(TimeValue t, ModContext& mc, ObjectState* os, INode* node) override;
	Interval LocalValidity(TimeValue t) override;

	// From BaseObject
	BOOL ChangeTopology() override { return FALSE; }
	CreateMouseCallBack* GetCreateMouseCallBack() override { return nullptr; }
	void BeginEditParams(IObjParam* ip, ULONG flags, Animatable* prev) override;
	void EndEditParams(IObjParam* ip, ULONG flags, Animatable* next) override;

	// From ReferenceMaker / ReferenceTarget
	int NumRefs() override { return 1; }
	RefTargetHandle GetReference(int i) override { return (i == PBLOCK_REF) ? pblock : nullptr; }
	RefTargetHandle Clone(RemapDir& remap) override;
	RefResult NotifyRefChanged(const Interval& changeInt, RefTargetHandle hTarget, PartID& partID, RefMessage message, BOOL propagate) override;

	// Loading/Saving
	IOResult Load(ILoad* iload) override { return Modifier::Load(iload); }
	IOResult Save(ISave* isave) override { return Modifier::Save(isave); }

protected:
	void SetReference(int i, RefTargetHandle rtarg) override
	{
		if (i == PBLOCK_REF)
			pblock = static_cast<IParamBlock2*>(rtarg);
	}

private:
	IParamBlock2* pblock = nullptr; // Ref 0
};

//--- Class descriptor --------------------------------------------------------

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

//--- Parameter block ---------------------------------------------------------

static ParamBlockDesc2 roofdesigner_param_blk(
	roofdesigner_params, _T("params"), 0, GetRoofDesignerDesc(),
	P_AUTO_CONSTRUCT + P_AUTO_UI, PBLOCK_REF,
	// rollout
	IDD_PANEL, IDS_PARAMS, 0, 0, nullptr,
	// params go here
	p_end
);

//--- RoofDesigner ------------------------------------------------------------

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

void RoofDesigner::ModifyObject(TimeValue /*t*/, ModContext& /*mc*/, ObjectState* /*os*/, INode* /*node*/)
{
	// Empty modifier: the object flows up the stack unchanged.
}

void RoofDesigner::BeginEditParams(IObjParam* ip, ULONG flags, Animatable* prev)
{
	TimeValue t = ip->GetTime();
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_BEGIN_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_ON);
	SetAFlag(A_MOD_BEING_EDITED);

	GetRoofDesignerDesc()->BeginEditParams(ip, this, flags, prev);
}

void RoofDesigner::EndEditParams(IObjParam* ip, ULONG flags, Animatable* next)
{
	GetRoofDesignerDesc()->EndEditParams(ip, this, flags, next);

	TimeValue t = ip->GetTime();
	ClearAFlag(A_MOD_BEING_EDITED);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_END_EDIT);
	NotifyDependents(Interval(t, t), PART_ALL, REFMSG_MOD_DISPLAY_OFF);
}

RefTargetHandle RoofDesigner::Clone(RemapDir& remap)
{
	RoofDesigner* newmod = new RoofDesigner();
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
