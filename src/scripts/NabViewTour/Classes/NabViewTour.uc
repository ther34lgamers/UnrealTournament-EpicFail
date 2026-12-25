//=============================================================================
// NabViewTour: a fixed tour of a map's views for renderer comparisons (docs/NABGPUDRV.md, scripts/parity.sh).
// Visits the map's PlayerStarts in actor-list order (the same on every run), places the local player on each with the
// start's rotation, takes an engine screenshot ("shot") after StopDelay seconds, and quits after the last one. No input is
// needed, so the same views come out of every render device.
//   ?Mutator=NabViewTour.NabViewTour     [NabViewTour.NabViewTour] StartDelay, StopDelay, MaxStops (0 = all)
//=============================================================================
class NabViewTour expands Mutator config(System);
// (Botpack is needed for DeathMatchPlus: it is in the standard EditPackages before this package.)

var() config float StartDelay;      // seconds before the first stop (map load, first frames)
var() config float StopDelay;       // seconds from placing the player to the screenshot (the player lands, textures arrive)
var() config int MaxStops;          // 0: every PlayerStart
var() config bool bSteadyLights;    // animated lights (pulse, flicker, strobe, ...) made steady: renderers that run at different
                                    // speeds would otherwise take their screenshots at different points of the animation
var() config bool bFreezeTime;      // game time slowed to 1% for the tour (animated and panning textures, effects hold still; the
                                    // tour's own timers are scaled to match)
var() config bool bStillScenery;    // rotating actors (sky zones, decorations, pickups; not pawns) stopped, for the same reason

var NavigationPoint Stops[64];
var int NumStops, Cur;
var bool bShotPending, bExitPending, bStarted;
var PlayerPawn Viewer;

function PostBeginPlay()
{
	local PlayerStart S;
	local Actor A;
	local int Steadied, Stopped;

	Super.PostBeginPlay();
	if (bSteadyLights)
		foreach AllActors(class'Actor', A)
			if (A.LightType != LT_None && A.LightType != LT_Steady)
			{
				A.LightType = LT_Steady;
				Steadied++;
			}
	if (bStillScenery)
		foreach AllActors(class'Actor', A)
			if (A.Physics == PHYS_Rotating && Pawn(A) == None)
			{
				A.RotationRate.Pitch = 0;
				A.RotationRate.Yaw = 0;
				A.RotationRate.Roll = 0;
				Stopped++;
			}
	foreach AllActors(class'PlayerStart', S)
		if (NumStops < ArrayCount(Stops))
			Stops[NumStops++] = S;
	if (MaxStops > 0 && NumStops > MaxStops)
		NumStops = MaxStops;
	Log("NabViewTour:" @ NumStops @ "stops," @ Steadied @ "animated lights made steady," @ Stopped @ "rotating actors stopped");
	SetTimer(FMax(StartDelay, 0.5), false);
}

function PlayerPawn FindViewer()
{
	local Pawn P;

	for (P = Level.PawnList; P != None; P = P.NextPawn)
		if (PlayerPawn(P) != None && Viewport(PlayerPawn(P).Player) != None)
			return PlayerPawn(P);
	return None;
}

function Timer()
{
	if (Viewer == None)
		Viewer = FindViewer();
	if (Viewer == None)
	{
		SetTimer(0.5, false);
		return;
	}
	// A standalone DeathMatchPlus waits for the player's "ready" (Fire) before it starts the match and respawns everyone:
	// start it here, then let the respawn settle, so the views have the weapon and the in-play HUD.
	if (!bStarted)
	{
		if (DeathMatchPlus(Level.Game) != None && !DeathMatchPlus(Level.Game).bStartMatch)
			DeathMatchPlus(Level.Game).StartMatch();
		bStarted = true;
		Log("NabViewTour: match started");
		SetTimer(1.5, false);
		return;
	}
	if (bExitPending)
	{
		Log("NabViewTour: done");
		Viewer.ConsoleCommand("exit");
		return;
	}
	if (bShotPending)
	{
		Viewer.ConsoleCommand("shot");
		bShotPending = false;
		Cur++;
	}
	if (Cur >= NumStops)
	{
		bExitPending = true;            // quit one timer later, so the last screenshot is taken first
		SetTimer(1.0 * Level.TimeDilation, false);
		return;
	}
	if (bFreezeTime && Level.TimeDilation > 0.011)
		Level.TimeDilation = 0.01;
	Log("NabViewTour: stop" @ (Cur + 1) @ Stops[Cur].Name);
	Viewer.SetLocation(Stops[Cur].Location);
	Viewer.SetRotation(Stops[Cur].Rotation);
	Viewer.ViewRotation = Stops[Cur].Rotation;
	Viewer.Velocity = vect(0, 0, 0);
	bShotPending = true;
	SetTimer(FMax(StopDelay, 0.5) * Level.TimeDilation, false);
}

defaultproperties
{
	StartDelay=4.0
	StopDelay=2.0
	MaxStops=8
	bSteadyLights=True
	bStillScenery=True
	bFreezeTime=True
}
