//=============================================================================
// UTPad: gamepad play for Unreal Tournament on OldUnreal 469e, unmodified (the game reads pads only as raw joystick axes).
//
// Ported from DS9 The Fallen's DS9Gamepad, itself NAB RePumped's NabGamepad: the same backend (UTPadNatives), radial dead
// zones, response curves, look ramping, console-style aim assist and rumble, with Unreal Tournament's commands and four stick
// layouts:
//  * held commands press the game's input buttons while the pad button is down (Fire, AltFire, Duck, Jump, Walking, Strafe,
//    ShowScores, FeignDeath is once); Jump and Duck also swim up/down;
//  * other commands run once per press (weapons, translocator, taunts, the voice menu, menu, any console command);
//  * the move stick drives aBaseY/aStrafe like the movement keys, the look stick aTurn/aLookUp.
// Stock UT cannot be changed (network compatibility), so nothing calls this from PlayerPawn: UTPadConsole (the console class
// the port's ini names) calls Process once a frame while playing. The engine adds input events to the player's axes between
// its ticks and clears them after PlayerTick, so what is added here is used by the next PlayerInput, as a mouse move is.
// While a menu is open the console calls PollUI (a cursor on the stick). Settings: User.ini [UTPad.UTPad], edited on
// Mod > Gamepad (UTPadClientWindow).
//=============================================================================
class UTPad extends Object
	config(User);

// ---- general ----
var() config bool  bEnabled;
var() config bool  bDebug;                   // log pad state four times a second (DebugInterval)
var config float   DebugInterval;             // seconds between bDebug's lines (0: every frame)
var() config float TriggerThreshold;        // trigger pull that counts as a button press

// ---- sticks ----
var() config int   StickLayout;             // 0 default (left move, right look), 1 southpaw (swapped),
                                            // 2 legacy (left: forward/turn, right: strafe/look up-down), 3 legacy southpaw
var() config float LeftDeadzone;            // radial inner dead zone, 0..0.5
var() config float RightDeadzone;
var() config float OuterDeadzone;           // stick travel treated as full, 0.5..1
var() config float LookCurve;               // response exponent: 1 linear, 2 fine control near the centre
var() config float MoveCurve;
var() config float LookSpeedYaw;            // degrees per second at full deflection (FOV 90)
var() config float LookSpeedPitch;
var() config bool  bInvertY;

// ---- look ramping ----
var() config bool  bLookRamp;
var() config float RampTime;                // seconds of full deflection to reach the maximum boost
var() config float RampMax;                 // look speed multiplier at full ramp
var() config float RampThreshold;           // stick magnitude that starts the ramp
var() config float RampDecay;               // seconds to lose the ramp once released

// ---- aim assist ----
var() config float AimAssist;               // master strength 0..1 (0 = off)
var() config float AimSlowdown;             // 0..1: how much to slow the stick near a target
var() config float AimMagnetism;            // 0..1: how strongly the view is pulled toward a target
var() config float AimRange;                // largest assist distance (world units)
var() config float AimCone;                 // assist cone half angle (degrees, widened for big/near targets)

// ---- bindings: 0..14 pad buttons (A B X Y Back Guide Start LS RS LB RB Up Down Left Right), 15 LT, 16 RT ----
var() config string ButtonBind[17];

// ---- feedback ----
var() config bool  bRumble;
var() config float RumbleScale;

// ---- menus ----
var() config float CursorSpeed;             // menu cursor, pixels per second at full stick

// ---- runtime state ----
var bool   bConnected, bWasConnected, bInUI;
var int    OldMask, UIOldMask, UIMask;
var int    SuppressMask;                     // buttons still down from a menu: ignored in play until released
var float  UILX, UILY, UIRX, UIRY;
var float  RampValue;
var Pawn   AimTarget;
var string PadName;
var float  NextDebugTime;
var int    LastHealth, LastFireState;
var float  NextFirePulse;
var string HeldCmd[12];                     // held commands the pad has pressed (released when no slot holds them any more)
var int    LastPressed, PressSerial;        // the last pressed slot (the options page's "press a button" assignment)

// aTurn units per degree/second: UpdateRotation adds 32*dt*aTurn rotation units (65536 = 360 degrees) and PlayerMove scales
// aTurn/aLookUp by 0.24 first, so degrees/second = aTurn * 32 * 0.24 / 182.04
const DEG_TO_AXIS = 23.70;
// The movement keys ("Axis aBaseY Speed=300") reach PlayerInput as 6000 (key axis speeds are scaled by 20).
const MOVE_AXIS = 6000.0;
// The values above are what PlayerInput is to see. UTPad sets the axes from the console's Tick, before the engine reads the frame's
// input, and the engine then multiplies every input axis by 20 / frame time (what turns a held key's Speed into the 20x above). So
// each addition is made InputScale = frame time / 20 times as large. (Without it the look stick turned the view several hundred
// times too fast, a frame time to the turn: 2.8 turns a frame at half tilt; measured on Linux and macOS, 2026-12-13.)
var float  InputScale;

static function string SlotName( int i )
{
	switch( i )
	{
		case 0: return "A";            case 1: return "B";             case 2: return "X";
		case 3: return "Y";            case 4: return "Back";          case 5: return "Guide";
		case 6: return "Start";        case 7: return "Left stick";    case 8: return "Right stick";
		case 9: return "LB";           case 10: return "RB";           case 11: return "D-pad up";
		case 12: return "D-pad down";  case 13: return "D-pad left";   case 14: return "D-pad right";
		case 15: return "LT";          case 16: return "RT";
	}
	return "?";
}

// the input button a held command presses, or "" for a command that runs once per press
static function string HeldVar( string Cmd )
{
	if( Cmd ~= "Fire" ) return "bFire";
	if( Cmd ~= "AltFire" ) return "bAltFire";
	if( Cmd ~= "Duck" ) return "bDuck";
	if( Cmd ~= "Jump" ) return "bExtra1";       // nothing in UT reads it: Jump() runs on the press, aUp while held
	if( Cmd ~= "Walking" ) return "bRun";
	if( Cmd ~= "Strafe" ) return "bStrafe";
	if( Cmd ~= "Look" ) return "bLook";
	if( Cmd ~= "ShowScores" ) return "bExtra2";  // the score board while held
	return "";
}

function float Pow( float X, float Y )
{
	if( X <= 0.0 )
		return 0.0;
	return Exp( Y * Loge( X ) );
}

// radial dead zone and response curve: returns the shaped magnitude; OX/OY keep the direction
function float Shape( float X, float Y, float Inner, float Curve, out float OX, out float OY )
{
	local float M, M2, Span;

	M = Sqrt( X * X + Y * Y );
	OX = 0; OY = 0;
	if( M <= Inner )
		return 0.0;
	Span = FMax( 0.05, OuterDeadzone - Inner );
	M2 = FClamp( (M - Inner) / Span, 0.0, 1.0 );
	M2 = Pow( M2, FMax( 0.1, Curve ) );
	OX = X / M * M2;
	OY = Y / M * M2;
	return M2;
}

function float DegDiff( int A, int B )
{
	local int D;

	D = (A - B) & 65535;
	if( D > 32767 )
		D -= 65536;
	return D * 0.0054931640625;                 // 360/65536
}

// Anybody alive who is not on the player's team: bots and players in a match, creatures in a monster map.
function bool IsEnemy( PlayerPawn P, Pawn T )
{
	if( T == None || T == P || T.Health <= 0 || T.bHidden || T.IsA('Spectator') || T.IsA('FlockPawn') || T.IsA('FlockMasterPawn') )
		return false;
	if( P.GameReplicationInfo != None && P.GameReplicationInfo.bTeamGame && P.PlayerReplicationInfo != None
		&& T.PlayerReplicationInfo != None && T.PlayerReplicationInfo.Team == P.PlayerReplicationInfo.Team )
		return false;
	return T.bIsPlayer || T.IsA('ScriptedPawn');
}

// The best visible enemy near the crosshair: slow factor for the stick (1 = none) and the turn (degrees/second) that
// magnetism adds.
function AimAssistUpdate( PlayerPawn P, float DeltaTime, float StickMag, out float SlowFactor, out float YawPull, out float PitchPull )
{
	local Pawn T, Best;
	local vector Eye, Aim;
	local rotator R, V;
	local float Dist, Dy, Dp, Ang, Cone, Score, BestScore, BestDy, BestDp, BestAng, BestCone, Falloff, Strength, Rate;

	SlowFactor = 1.0; YawPull = 0.0; PitchPull = 0.0;
	if( AimAssist <= 0.0 || P == None )
	{
		AimTarget = None;
		return;
	}
	Eye = P.Location;
	Eye.Z += P.EyeHeight;
	V = P.ViewRotation;
	BestScore = 99999.0;
	foreach P.AllActors( class'Pawn', T )
	{
		if( !IsEnemy( P, T ) )
			continue;
		Dist = VSize( T.Location - Eye );
		if( Dist > AimRange || Dist < 64.0 )
			continue;
		Aim = T.Location;
		Aim.Z += T.CollisionHeight * 0.35;
		R = rotator( Aim - Eye );
		Dy = DegDiff( R.Yaw, V.Yaw );
		Dp = DegDiff( R.Pitch, V.Pitch );
		Ang = Sqrt( Dy * Dy * Square( Cos( Dp * 0.0174533 ) ) + Dp * Dp );
		Cone = AimCone + Atan( T.CollisionRadius / Dist ) * 57.29578;
		if( T == AimTarget )
			Cone *= 1.5;                         // hysteresis: stay with the current target
		if( Ang > Cone || !P.FastTrace( Aim, Eye ) )
			continue;
		Score = Ang / Cone + Dist / AimRange * 0.25;
		if( Score < BestScore )
		{
			BestScore = Score; Best = T; BestDy = Dy; BestDp = Dp; BestAng = Ang; BestCone = Cone;
		}
	}
	AimTarget = Best;
	if( Best == None )
		return;
	Falloff = FClamp( 1.0 - BestAng / BestCone, 0.0, 1.0 );
	if( StickMag > 0.0 )
		SlowFactor = 1.0 - FClamp( AimSlowdown, 0.0, 1.0 ) * AimAssist * (0.35 + 0.65 * Falloff);
	Strength = FClamp( AimMagnetism, 0.0, 1.0 ) * AimAssist * Falloff;
	if( Strength > 0.0 && StickMag > 0.0 )
	{
		Rate = 6.0 * Strength;                   // fraction of the remaining error closed per second
		YawPull = BestDy * Rate;
		PitchPull = BestDp * Rate;
		if( DeltaTime > 0.0 )
		{
			if( Abs( YawPull ) * DeltaTime > Abs( BestDy ) ) YawPull = BestDy / DeltaTime;
			if( Abs( PitchPull ) * DeltaTime > Abs( BestDp ) ) PitchPull = BestDp / DeltaTime;
		}
	}
}

// A command that runs once per press. Names that are also input aliases (NextWeapon is "NextWeapon") would resolve to the
// alias and do nothing as a console command: those call the pawn directly.
function RunCommand( PlayerPawn P, string Cmd )
{
	if( Cmd == "" )
		return;
	if( Cmd ~= "NextWeapon" )             { P.NextWeapon(); return; }
	if( Cmd ~= "PrevWeapon" )             { P.PrevWeapon(); return; }
	if( Cmd ~= "InventoryActivate" )      { P.ActivateItem(); return; }
	if( Cmd ~= "InventoryNext" )          { P.NextItem(); return; }
	if( Cmd ~= "InventoryPrevious" )      { P.PrevItem(); return; }
	if( Cmd ~= "ShowMenu" )
	{
		// PlayerPawn.ShowMenu is Unreal's old menu (UT has none: the console would hang in Menuing); UT's menu is the Escape key's
		if( UTPadConsole( P.Player.Console ) != None )
			UTPadConsole( P.Player.Console ).PadMenu();
		return;
	}
	if( Cmd ~= "FeignDeath" )             { P.FeignDeath(); return; }
	if( Cmd ~= "ThrowWeapon" )            { P.ThrowWeapon(); return; }
	if( Cmd ~= "BestWeapon" )             { P.SwitchToBestWeapon(); return; }
	if( Cmd ~= "Translocator" )           { P.ConsoleCommand( "GetWeapon Translocator" ); return; }
	if( Cmd ~= "CenterView" )             { P.ViewRotation.Pitch = 0; return; }
	if( bDebug )
		Log( "UTPad: "$Cmd$" -> ["$P.ConsoleCommand( Cmd )$"]" );
	else
		P.ConsoleCommand( Cmd );
}

// Held commands: pressed while any slot bound to them is down.
function UpdateHeld( PlayerPawn P, int Mask )
{
	local int i, j, k;
	local string Cmd;
	local bool bDown;

	// what is held now
	for( i = 0; i < 17; i++ )
	{
		Cmd = ButtonBind[i];
		if( (Mask & (1 << i)) == 0 || HeldVar( Cmd ) == "" )
			continue;
		for( j = 0; j < 12; j++ )
			if( HeldCmd[j] ~= Cmd )
				break;
		if( j < 12 )
			continue;                            // already held
		for( j = 0; j < 12; j++ )
			if( HeldCmd[j] == "" )
				break;
		if( j == 12 )
			continue;
		HeldCmd[j] = Cmd;
		P.SetPropertyText( HeldVar( Cmd ), "1" );
		if( bDebug )
			Log( "UTPad: hold "$Cmd$" ("$HeldVar( Cmd )$" = "$P.GetPropertyText( HeldVar( Cmd ) )$")" );
		if( Cmd ~= "Fire" ) P.Fire( 0 );
		else if( Cmd ~= "AltFire" ) P.AltFire( 0 );
		else if( Cmd ~= "Jump" ) P.Jump( 0 );
		else if( Cmd ~= "ShowScores" ) P.bShowScores = true;
	}
	// what was let go
	for( j = 0; j < 12; j++ )
	{
		if( HeldCmd[j] == "" )
			continue;
		bDown = false;
		for( k = 0; k < 17; k++ )
			if( (Mask & (1 << k)) != 0 && ButtonBind[k] ~= HeldCmd[j] )
				bDown = true;
		if( bDown )
		{
			// swimming and flying: Jump and Duck also push up/down, as their key aliases do (Axis aUp Speed=+-300)
			if( HeldCmd[j] ~= "Jump" ) P.aUp += MOVE_AXIS * InputScale;
			else if( HeldCmd[j] ~= "Duck" ) P.aUp -= MOVE_AXIS * InputScale;
			continue;
		}
		P.SetPropertyText( HeldVar( HeldCmd[j] ), "0" );
		if( HeldCmd[j] ~= "ShowScores" ) P.bShowScores = false;
		if( bDebug )
			Log( "UTPad: release "$HeldCmd[j] );
		HeldCmd[j] = "";
	}
}

// Release anything the pad holds (menus opened, pad unplugged, disabled).
function ReleaseAll( PlayerPawn P )
{
	local int j;

	for( j = 0; j < 12; j++ )
		if( HeldCmd[j] != "" )
		{
			if( P != None )
				P.SetPropertyText( HeldVar( HeldCmd[j] ), "0" );
			HeldCmd[j] = "";
		}
	RampValue = 0.0; AimTarget = None;
}

function Rumble( float Low, float High, float Seconds )
{
	if( bRumble && RumbleScale > 0.0 )
		class'UTPadNatives'.static.PadRumble( Low * RumbleScale, High * RumbleScale, Seconds );
}

// rumble for shots and damage
function Feedback( PlayerPawn P )
{
	local int St, Dmg;
	local float S;

	if( !bRumble || P == None )
	{
		if( P != None ) LastHealth = P.Health;
		return;
	}
	if( LastHealth > 0 && P.Health < LastHealth )
	{
		Dmg = LastHealth - P.Health;
		if( P.Health <= 0 )
			Rumble( 1.0, 0.9, 0.6 );
		else
		{
			S = FClamp( Dmg / 30.0, 0.25, 1.0 );
			Rumble( 0.3 + 0.7 * S, 0.2 + 0.6 * S, 0.12 + 0.28 * S );
		}
	}
	LastHealth = P.Health;
	St = 0;
	if( P.Health > 0 && P.Weapon != None )
	{
		if( P.Weapon.IsInState('NormalFire') )
			St = 1;
		else if( P.Weapon.IsInState('AltFiring') )
			St = 2;
	}
	if( St != 0 && (St != LastFireState || P.Level.TimeSeconds >= NextFirePulse) )
	{
		NextFirePulse = P.Level.TimeSeconds + 0.16;
		if( St == 1 )
			Rumble( 0.06, 0.33, 0.07 );
		else
			Rumble( 0.21, 0.45, 0.12 );
	}
	LastFireState = St;
}

// The pad's state with the triggers as slots 15 and 16; false without a pad.
function bool Poll( out float LX, out float LY, out float RX, out float RY, out int Mask )
{
	local float LT, RT;

	bConnected = class'UTPadNatives'.static.PadPoll( LX, LY, RX, RY, LT, RT, Mask );
	if( bConnected && PadName == "" )
		PadName = class'UTPadNatives'.static.PadName();
	if( !bConnected )
		PadName = "";
	if( LT > TriggerThreshold ) Mask = Mask | (1 << 15);
	if( RT > TriggerThreshold ) Mask = Mask | (1 << 16);
	return bConnected;
}

// While a menu is open (UTPadConsole): nothing is run, the live state is published for the menu navigation and presses
// are recorded (the options page's button assignment). Returns the buttons newly pressed since the last call.
function int PollUI( PlayerPawn P )
{
	local float LX, LY, RX, RY;
	local int Mask, Pressed, i;

	if( !bInUI )
	{
		ReleaseAll( P );
		bInUI = true;
	}
	if( !Poll( LX, LY, RX, RY, Mask ) || !bEnabled )
	{
		UIMask = 0; UIOldMask = 0; UILX = 0; UILY = 0; UIRX = 0; UIRY = 0;
		return 0;
	}
	UIMask = Mask; UILX = LX; UILY = LY; UIRX = RX; UIRY = RY;
	Pressed = Mask & ~UIOldMask;
	for( i = 0; i < 17; i++ )
		if( (Pressed & (1 << i)) != 0 )
		{
			LastPressed = i;
			PressSerial++;
		}
	UIOldMask = Mask;
	OldMask = Mask;
	SuppressMask = Mask;                         // what is still held when the game resumes does nothing there (B closing
	                                             // the menu must not crouch) until it is let go
	if( P != None )
		LastHealth = P.Health;
	return Pressed;
}

// The sticks as the layout assigns them: (MX, MY) moves, (KX, KY) looks.
function Layout( float LX, float LY, float RX, float RY, out float MX, out float MY, out float KX, out float KY )
{
	switch( StickLayout )
	{
		case 1:  MX = RX; MY = RY; KX = LX; KY = LY; break;      // southpaw
		case 2:  MX = RX; MY = LY; KX = LX; KY = RY; break;      // legacy: left forward/turn, right strafe/look
		case 3:  MX = LX; MY = RY; KX = RX; KY = LY; break;      // legacy southpaw
		default: MX = LX; MY = LY; KX = RX; KY = RY; break;
	}
}

// Called by UTPadConsole once per frame while playing.
function Process( PlayerPawn P, float DeltaTime )
{
	local float LX, LY, RX, RY, MX, MY, KX, KY, OX, OY, SX, SY;
	local float LMag, RMag, FOVScale, Speed, SlowFactor, YawPull, PitchPull;
	local int Mask, Changed, i;

	bInUI = false;
	if( !Poll( LX, LY, RX, RY, Mask ) || !bEnabled )
	{
		if( bWasConnected )
			ReleaseAll( P );
		bWasConnected = false;
		OldMask = 0; UIOldMask = 0;
		return;
	}
	bWasConnected = true;
	InputScale = DeltaTime / 20.0;
	UIOldMask = Mask;
	SuppressMask = SuppressMask & Mask;
	Mask = Mask & ~SuppressMask;
	Feedback( P );

	// once-per-press commands
	Changed = Mask & ~OldMask;
	for( i = 0; i < 17; i++ )
		if( (Changed & (1 << i)) != 0 )
		{
			LastPressed = i;
			PressSerial++;
			if( HeldVar( ButtonBind[i] ) == "" )
				RunCommand( P, ButtonBind[i] );
		}
	OldMask = Mask;
	UpdateHeld( P, Mask );

	FOVScale = P.DesiredFOV * 0.01111;
	Layout( LX, LY, RX, RY, MX, MY, KX, KY );

	// the move stick, as the movement keys
	LMag = Shape( MX, MY, LeftDeadzone, MoveCurve, OX, OY );
	if( LMag > 0.0 )
	{
		P.aStrafe += OX * MOVE_AXIS * InputScale;
		P.aBaseY += OY * MOVE_AXIS * InputScale;
	}

	// the look stick
	RMag = Shape( KX, KY, RightDeadzone, LookCurve, SX, SY );
	if( bLookRamp )
	{
		if( RMag >= RampThreshold )
			RampValue = FMin( 1.0, RampValue + DeltaTime / FMax( 0.05, RampTime ) );
		else
			RampValue = FMax( 0.0, RampValue - DeltaTime / FMax( 0.02, RampDecay ) );
		Speed = 1.0 + (RampMax - 1.0) * RampValue * RampValue * (3.0 - 2.0 * RampValue);
	}
	else
		Speed = 1.0;
	AimAssistUpdate( P, DeltaTime, RMag, SlowFactor, YawPull, PitchPull );
	if( bInvertY )
		SY = -SY;
	P.aTurn += (SX * LookSpeedYaw * Speed * SlowFactor * FOVScale + YawPull) * DEG_TO_AXIS * InputScale;
	P.aLookUp += (SY * LookSpeedPitch * Speed * SlowFactor * FOVScale + PitchPull) * DEG_TO_AXIS * InputScale;
	if( bDebug && (P.Level.TimeSeconds >= NextDebugTime || P.aMouseX != 0 || P.aMouseY != 0) )
	{
		NextDebugTime = P.Level.TimeSeconds + DebugInterval;
		Log( "UTPad L="$LX$","$LY$" R="$RX$","$RY$" mask="$Mask$" ramp="$RampValue$" slow="$SlowFactor$" target="$AimTarget$" aTurn="$P.aTurn$" aBaseY="$P.aBaseY$" aStrafe="$P.aStrafe$" aLookUp="$P.aLookUp$" aMouse="$P.aMouseX$","$P.aMouseY$" view="$P.ViewRotation.Pitch$","$P.ViewRotation.Yaw$" dt="$DeltaTime$" bFire="$P.bFire$" state="$P.GetStateName() );
	}
}

// ---- helpers of the options page ----

// Bind Cmd to a slot: the slot's old command is dropped and Cmd leaves its other slots.
function AssignBinding( string Cmd, int Slot )
{
	local int i;

	if( Slot < 0 || Slot > 16 )
		return;
	if( Cmd != "" )
		for( i = 0; i < 17; i++ )
			if( ButtonBind[i] ~= Cmd )
				ButtonBind[i] = "";
	ButtonBind[Slot] = Cmd;
}

// 0 off, 1 low, 2 standard, 3 high
function ApplyAimPreset( int Level )
{
	switch( Level )
	{
		case 0: AimAssist = 0.0; break;
		case 1: AimAssist = 0.35; AimSlowdown = 0.30; AimMagnetism = 0.20; AimRange = 2500.0; AimCone = 5.0; break;
		case 2: AimAssist = 0.60; AimSlowdown = 0.50; AimMagnetism = 0.40; AimRange = 3000.0; AimCone = 6.0; break;
		case 3: AimAssist = 0.90; AimSlowdown = 0.70; AimMagnetism = 0.70; AimRange = 4000.0; AimCone = 9.0; break;
	}
}

function int AimPreset()
{
	if( AimAssist <= 0.0 ) return 0;
	if( AimAssist < 0.5 ) return 1;
	if( AimAssist < 0.8 ) return 2;
	return 3;
}

function ResetToDefaults()
{
	bEnabled = true; TriggerThreshold = 0.30; StickLayout = 0;
	LeftDeadzone = 0.20; RightDeadzone = 0.15; OuterDeadzone = 0.95;
	LookCurve = 1.80; MoveCurve = 1.00; LookSpeedYaw = 220.0; LookSpeedPitch = 150.0; bInvertY = false;
	bLookRamp = true; RampTime = 0.40; RampMax = 1.60; RampThreshold = 0.90; RampDecay = 0.15;
	ApplyAimPreset( 2 );
	bRumble = true; RumbleScale = 1.0; CursorSpeed = 700.0;
	ButtonBind[0] = "Jump"; ButtonBind[1] = "Duck"; ButtonBind[2] = "Translocator"; ButtonBind[3] = "BestWeapon";
	ButtonBind[4] = "ShowScores"; ButtonBind[5] = ""; ButtonBind[6] = "ShowMenu"; ButtonBind[7] = "Walking";
	ButtonBind[8] = "FeignDeath"; ButtonBind[9] = "PrevWeapon"; ButtonBind[10] = "NextWeapon"; ButtonBind[11] = "SpeechMenuToggle";
	ButtonBind[12] = "ThrowWeapon"; ButtonBind[13] = "Taunt Wave"; ButtonBind[14] = "Taunt Victory1";
	ButtonBind[15] = "AltFire"; ButtonBind[16] = "Fire";
}

defaultproperties
{
	DebugInterval=0.25
	bEnabled=True
	TriggerThreshold=0.30
	LeftDeadzone=0.20
	RightDeadzone=0.15
	OuterDeadzone=0.95
	LookCurve=1.80
	MoveCurve=1.00
	LookSpeedYaw=220.0
	LookSpeedPitch=150.0
	bLookRamp=True
	RampTime=0.40
	RampMax=1.60
	RampThreshold=0.90
	RampDecay=0.15
	AimAssist=0.60
	AimSlowdown=0.50
	AimMagnetism=0.40
	AimRange=3000.0
	AimCone=6.0
	ButtonBind(0)="Jump"
	ButtonBind(1)="Duck"
	ButtonBind(2)="Translocator"
	ButtonBind(3)="BestWeapon"
	ButtonBind(4)="ShowScores"
	ButtonBind(6)="ShowMenu"
	ButtonBind(7)="Walking"
	ButtonBind(8)="FeignDeath"
	ButtonBind(9)="PrevWeapon"
	ButtonBind(10)="NextWeapon"
	ButtonBind(11)="SpeechMenuToggle"
	ButtonBind(12)="ThrowWeapon"
	ButtonBind(13)="Taunt Wave"
	ButtonBind(14)="Taunt Victory1"
	ButtonBind(15)="AltFire"
	ButtonBind(16)="Fire"
	bRumble=True
	RumbleScale=1.00
	CursorSpeed=700.0
}
