//**************************************************************************/
// DESCRIPTION: DLL entry points for the RoofDesigner plugin
//**************************************************************************/

#include "RoofDesigner.h"

extern ClassDesc2* GetRoofDesignerDesc();

HINSTANCE hInstance;

BOOL WINAPI DllMain(HINSTANCE hinstDLL, ULONG fdwReason, LPVOID /*lpvReserved*/)
{
	if (fdwReason == DLL_PROCESS_ATTACH)
	{
		MaxSDK::Util::UseLanguagePackLocale();
		hInstance = hinstDLL;
		DisableThreadLibraryCalls(hInstance);
		// Do not initialize anything here. Use LibInitialize() instead.
	}
	return TRUE;
}

__declspec(dllexport) const TCHAR* LibDescription()
{
	return GetString(IDS_LIBDESCRIPTION);
}

// Update this number when adding a new plugin class.
__declspec(dllexport) int LibNumberClasses()
{
	return 1;
}

__declspec(dllexport) ClassDesc* LibClassDesc(int i)
{
	switch (i)
	{
	case 0: return GetRoofDesignerDesc();
	default: return nullptr;
	}
}

__declspec(dllexport) ULONG LibVersion()
{
	return VERSION_3DSMAX;
}

// Called once, right after the plugin is loaded.
__declspec(dllexport) int LibInitialize()
{
	return TRUE;
}

// Called once, just before the plugin is unloaded.
__declspec(dllexport) int LibShutdown()
{
	return TRUE;
}

TCHAR* GetString(int id)
{
	static TCHAR buf[256];

	if (hInstance)
		return LoadString(hInstance, id, buf, _countof(buf)) ? buf : nullptr;

	return nullptr;
}
