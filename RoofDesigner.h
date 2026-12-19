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

// Parameter IDs (add new parameters to the end to keep saved files loadable)
enum
{
};
