//=============================================================================
// NabSettingsTest: opens 469's Advanced Video Driver Settings window for the render device in use, a few seconds into the
// map, and logs what the window lists (scripts/settings-window-test.sh). A test tool, not part of any release.
//=============================================================================
class NabSettingsTest expands Mutator;

function PostBeginPlay()
{
	Super.PostBeginPlay();
	SetTimer(10.0, false);
}

function Timer()
{
	local PlayerPawn P;
	local WindowConsole C;
	local string D;
	local int i;
	local UMenuAdvancedDriverWindow DW;
	local UMenuAdvancedDriverClientWindow CW;
	local UWindowWindow W;

	foreach AllActors(class'PlayerPawn', P)
	{
		if (Viewport(P.Player) == None)
			continue;
		C = WindowConsole(P.Player.Console);
		if (C == None)
		{
			Log("NabSettingsTest: no window console");
			return;
		}
		if (!C.bCreatedRoot || C.Root == None)
			C.CreateRootWindow(None);
		C.LaunchUWindow();
		D = P.ConsoleCommand("get ini:Engine.Engine.GameRenderDevice Class");
		i = InStr(D, "'");
		if (i != -1)
		{
			D = Mid(D, i + 1);
			D = Left(D, InStr(D, "'"));
		}
		class'UMenuAdvancedDriverClientWindow'.static.SetNextDriver(D, "", "");
		DW = UMenuAdvancedDriverWindow(C.Root.CreateWindow(class'UMenuAdvancedDriverWindow', 100, 100, 100, 100));
		Log("NabSettingsTest: opened for" @ D);
		W = DW.ClientArea;
		if (UWindowScrollingDialogClient(W) != None)
			W = UWindowScrollingDialogClient(W).ClientArea;
		CW = UMenuAdvancedDriverClientWindow(W);
		if (CW == None)
			Log("NabSettingsTest: the window's content is" @ W.Class);
		else
			for (i = 0; i < CW.RegistryProperties.Length; i++)
				Log("NabSettingsTest: entry" @ i @ CW.RegistryProperties[i].Object @ CW.RegistryControls[i].Class.Name @ CW.RegistryProperties[i].RangeMin @ CW.RegistryProperties[i].RangeMax @ CW.RegistryProperties[i].Step);
		Log("NabSettingsTest: done");
		return;
	}
	SetTimer(1.0, false);
}
