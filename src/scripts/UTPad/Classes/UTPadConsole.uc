//=============================================================================
// UTPadConsole: Unreal Tournament's console with the gamepad (UTPad). The port's ini names it ([Engine.Engine] Console=).
// Every frame: while playing, the pad drives the player (UTPad.Process); while the menus are up, the left stick moves the
// mouse cursor, A clicks, B closes the window, the D-pad sends the arrow keys, Start closes the menu.
// Without the native module (UTPad.so/.dll missing) the package does not load and the engine falls back to its own console.
//=============================================================================
class UTPadConsole extends UTConsole;

var UTPad Pad;
var bool bPadClickDown;
var globalconfig bool bHDSkins;              // the HD mesh skins, if the HD pack's Skins folder is installed (UTPadNatives.ApplyHDSkins)
var string SkinLevel;                        // the level the skins were last applied in
var float SkinTime;
var UWindowMenuBarItem FrameSelected;        // the menu that was open when the frame began
var float PadX, PadY, PadClock, PadLastMove;

function UTPad GetPad()
{
	if( Pad == None )
		Pad = new(None) class'UTPad';
	return Pad;
}

// The voice menu for a pad button (the keyboard holds SpeechKey; a pad press opens it, B or a second press closes it).
exec function SpeechMenuToggle()
{
	if( bShowSpeech )
		HideSpeech();
	else if( !bTyping && Viewport.Actor.PlayerReplicationInfo != None && Viewport.Actor.PlayerReplicationInfo.VoiceType != None )
	{
		ShowSpeech();
		bQuickKeyEnable = True;
		LaunchUWindow();
	}
}

// The menu, as the Escape key opens it.
function PadMenu()
{
	if( !KeyEvent( IK_Escape, IST_Press, 0 ) )
		LaunchUWindow();
}

event Tick( float Delta )
{
	Super.Tick( Delta );
	PadTick( Delta );
}

// A touch (or a fast mouse) moves and clicks within one frame; UWindow takes the mouse position only when it draws, so the click
// would land where the cursor was a frame ago. The position is taken again before every mouse button.
state UWindow
{
	event bool KeyEvent( EInputKey Key, EInputAction Action, float Delta )
	{
		if( (Key == IK_LeftMouse || Key == IK_RightMouse || Key == IK_MiddleMouse) && Root != None && Viewport.bWindowsMouseAvailable
			&& (Action == IST_Press || Action == IST_Release) && (PadLastMove == 0 || PadClock - PadLastMove > 0.5) )
		{
			if( Viewport.WindowsMouseX / Root.GUIScale != MouseX || Viewport.WindowsMouseY / Root.GUIScale != MouseY )
			{
				MouseX = Viewport.WindowsMouseX / Root.GUIScale;
				MouseY = Viewport.WindowsMouseY / Root.GUIScale;
				Root.MoveMouse( MouseX, MouseY );
			}
		}
		// With a menu open the bar opens the menu the cursor moves onto, and a click on an open menu's name closes it: a touch
		// there (move and click at once) would open and close it. The click is dropped when its own move opened the menu.
		if( Key == IK_LeftMouse && Action == IST_Press && UMenuRootWindow( Root ) != None && UMenuRootWindow( Root ).MenuBar != None
			&& UMenuRootWindow( Root ).MenuBar.Selected != None && UMenuRootWindow( Root ).MenuBar.Selected != FrameSelected )
		{
			FrameSelected = UMenuRootWindow( Root ).MenuBar.Selected;
			return true;
		}
		if( Action == IST_Press && FineSliderStep( Key ) )
			return true;
		return Super.KeyEvent( Key, Action, Delta );
	}
}

// Left and Right on a slider with a fractional step (FloatStep, 469d's; the Video page's Advanced window gives them): UWindow's
// slider steps by its whole-number Step, which is 0 there, and so by 1 (GammaMultiplier 1.75 went to 1.00, then 2.00 and 3.00).
// Here such a slider moves by its FloatStep. Others keep UWindow's own handling.
function bool FineSliderStep( EInputKey Key )
{
	local UWindowHSliderControl S;

	if( Root == None || (Key != IK_Left && Key != IK_Right) )
		return false;
	S = UWindowHSliderControl( Root.CheckKeyFocusWindow() );
	if( S == None || S.FloatStep == 0 )
		return false;
	if( Key == IK_Left )
		S.SetValue( S.Value - S.FloatStep );
	else
		S.SetValue( S.Value + S.FloatStep );
	return true;
}

function PadTick( float Delta )
{
	local PlayerPawn P;
	local int Pressed;
	local bool NewLevel;

	if( Viewport == None || Viewport.Actor == None )
		return;
	P = Viewport.Actor;
	// the HD skins: when a level starts, then every 5 seconds (classes, meshes and actors that arrive later); cheap, see UTPadNatives.cpp
	if( bHDSkins && P.Level != None && (string(P.Level) != SkinLevel || P.Level.TimeSeconds < SkinTime || P.Level.TimeSeconds - SkinTime > 5.0) )
	{
		NewLevel = string(P.Level) != SkinLevel || P.Level.TimeSeconds < SkinTime;
		SkinLevel = string(P.Level);
		SkinTime = P.Level.TimeSeconds;
		class'UTPadNatives'.static.ApplyHDSkins( NewLevel );
	}
	GetPad();
	if( bTyping )
		return;
	if( (bShowConsole || IsInState('UWindow')) && Root != None )
	{
		if( UMenuRootWindow( Root ) != None && UMenuRootWindow( Root ).MenuBar != None )
			FrameSelected = UMenuRootWindow( Root ).MenuBar.Selected;
		AddSliderReadouts( Root );
		Pressed = Pad.PollUI( P );
		PadCursor( Pressed, Delta );
		return;
	}
	if( P.Level.Pauser != "" )
	{
		if( (Pad.PollUI( P ) & (1 << 6)) != 0 )
			PadMenu();
		return;                                     // paused: the player's axes are not consumed, nothing may pile up in them
	}
	Pad.Process( P, Delta );
}

// Every visible menu slider gets the number UWindow does not draw: its value, after its label (UTPadSliderReadout, a window beside
// it that lets clicks through). Hidden windows are not walked; their sliders get theirs when shown.
function AddSliderReadouts( UWindowWindow W )
{
	local UWindowWindow C, S;
	local UTPadSliderReadout R;

	for( C = W.FirstChildWindow; C != None; C = C.NextSiblingWindow )
	{
		if( !C.bWindowVisible )
			continue;
		if( UWindowHSliderControl( C ) != None )
		{
			R = None;
			for( S = W.FirstChildWindow; S != None && R == None; S = S.NextSiblingWindow )
				if( UTPadSliderReadout( S ) != None && UTPadSliderReadout( S ).Slider == C )
					R = UTPadSliderReadout( S );
			if( R == None )
			{
				R = UTPadSliderReadout( W.CreateWindow( class'UTPadSliderReadout', C.WinLeft, C.WinTop, C.WinWidth, C.WinHeight ) );
				if( R != None )
				{
					R.Slider = UWindowHSliderControl( C );
					R.SendToBack();                 // painted before its slider: it can make room for the value (UTPadSliderReadout)
				}
			}
		}
		else if( UTPadSliderReadout( C ) == None )
			AddSliderReadouts( C );
	}
}

// the menus: a cursor on the left stick, A = left mouse button, B = close, the D-pad = arrow keys
function PadCursor( int Pressed, float Delta )
{
	local float M, X, Y, Speed;

	X = Pad.UILX; Y = Pad.UILY; M = Sqrt( X * X + Y * Y );
	PadClock += Delta;
	if( PadClock - PadLastMove > 0.5 )
	{
		PadX = MouseX; PadY = MouseY;                   // the system mouse leads again
	}
	if( M > 0.2 )
	{
		// WindowConsole takes MouseX/Y from the system mouse every frame (a warp shows there a frame later), so while the
		// stick moves the pad's own position leads and the system mouse is warped after it
		Speed = Pad.CursorSpeed * Square( FMin( 1.0, (M - 0.2) / 0.75 ) ) / M;
		PadX = FClamp( PadX + X * Speed * Delta, 0, Root.WinWidth - 1 );
		PadY = FClamp( PadY - Y * Speed * Delta, 0, Root.WinHeight - 1 );
		class'UTPadNatives'.static.WarpMouse( PadX * Root.GUIScale, PadY * Root.GUIScale );
		PadLastMove = PadClock;
	}
	if( PadClock - PadLastMove <= 0.5 )
	{
		MouseX = PadX; MouseY = PadY;
	}
	if( (Pad.UIMask & (1 << 0)) != 0 && !bPadClickDown )
	{
		bPadClickDown = true;
		Root.WindowEvent( WM_LMouseDown, None, MouseX, MouseY, EInputKey.IK_LeftMouse );
	}
	else if( (Pad.UIMask & (1 << 0)) == 0 && bPadClickDown )
	{
		bPadClickDown = false;
		Root.WindowEvent( WM_LMouseUp, None, MouseX, MouseY, EInputKey.IK_LeftMouse );
	}
	if( (Pressed & ((1 << 1) | (1 << 6))) != 0 )
	{
		if( bShowSpeech )
			HideSpeech();
		else
			KeyEvent( IK_Escape, IST_Press, 0 );        // B and Start: as the Escape key (closes the window, then the menu)
	}
	if( (Pressed & (1 << 11)) != 0 ) Root.WindowEvent( WM_KeyDown, None, MouseX, MouseY, EInputKey.IK_Up );
	if( (Pressed & (1 << 12)) != 0 ) Root.WindowEvent( WM_KeyDown, None, MouseX, MouseY, EInputKey.IK_Down );
	if( (Pressed & (1 << 13)) != 0 && !FineSliderStep( IK_Left ) ) Root.WindowEvent( WM_KeyDown, None, MouseX, MouseY, EInputKey.IK_Left );
	if( (Pressed & (1 << 14)) != 0 && !FineSliderStep( IK_Right ) ) Root.WindowEvent( WM_KeyDown, None, MouseX, MouseY, EInputKey.IK_Right );
}

defaultproperties
{
	bHDSkins=True
}
