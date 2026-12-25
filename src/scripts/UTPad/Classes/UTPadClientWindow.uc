//=============================================================================
// UTPadClientWindow: Mod > Gamepad. The pad's state, stick layout, look speed, invert, response curve, dead zone, aim assist
// (a level, or its strength, slowdown and pull one by one), vibration and what every pad button does (UTPad, saved in
// User.ini at once). From DS9 The Fallen's DS9_GamepadClientWindow.
//=============================================================================
class UTPadClientWindow extends UMenuPageWindow;

const NUM_SLOTS = 17;
const NUM_CMDS = 28;

var UTPad Pad;
var bool bInitialized;
var float ControlOffset;

var UMenuLabelControl StatusLabel, BindHeader;
var UWindowCheckbox EnableCheck, InvertCheck, RumbleCheck, RampCheck;
var UWindowHSliderControl LookSlider, DeadSlider, CurveSlider, AimStrength, AimSlow, AimPull;
var UWindowComboControl LayoutCombo, AimCombo;
var UWindowComboControl BindCombo[17];
var UWindowSmallButton DefaultsButton;

var localized string StatusText, NoPadText, EnableText, EnableHelp, InvertText, InvertHelp, RumbleText, RumbleHelp, RampText, RampHelp;
var localized string LookText, LookHelp, DeadText, DeadHelp, CurveText, CurveHelp, LayoutText, LayoutHelp, LayoutName[4];
var localized string AimText, AimHelp, AimLevel[5], StrengthText, StrengthHelp, SlowText, SlowHelp, PullText, PullHelp;
var localized string BindHeaderText, BindHelp, DefaultsText, DefaultsHelp, NoneText;
var string Cmd[28];
var localized string CmdName[28];

function Created()
{
	local int i;

	Super.Created();
	if( UTPadConsole( Root.Console ) != None )
		Pad = UTPadConsole( Root.Console ).GetPad();
	ControlOffset = 10;

	StatusLabel = UMenuLabelControl( CreateWindow( class'UMenuLabelControl', 10, ControlOffset, 280, 1 ) );
	ControlOffset += 20;

	EnableCheck = AddCheck( EnableText, EnableHelp );
	LayoutCombo = AddCombo( LayoutText, LayoutHelp );
	for( i = 0; i < 4; i++ )
		LayoutCombo.AddItem( LayoutName[i], string( i ) );
	LookSlider = AddSlider( LookText, LookHelp, 6, 45 );
	InvertCheck = AddCheck( InvertText, InvertHelp );
	CurveSlider = AddSlider( CurveText, CurveHelp, 10, 30 );
	RampCheck = AddCheck( RampText, RampHelp );
	DeadSlider = AddSlider( DeadText, DeadHelp, 5, 40 );

	AimCombo = AddCombo( AimText, AimHelp );
	for( i = 0; i < 5; i++ )
		AimCombo.AddItem( AimLevel[i], string( i ) );
	AimStrength = AddSlider( StrengthText, StrengthHelp, 0, 100 );
	AimSlow = AddSlider( SlowText, SlowHelp, 0, 100 );
	AimPull = AddSlider( PullText, PullHelp, 0, 100 );
	RumbleCheck = AddCheck( RumbleText, RumbleHelp );

	ControlOffset += 6;
	BindHeader = UMenuLabelControl( CreateWindow( class'UMenuLabelControl', 10, ControlOffset, 280, 1 ) );
	BindHeader.SetText( BindHeaderText );
	ControlOffset += 18;
	for( i = 0; i < NUM_SLOTS; i++ )
	{
		BindCombo[i] = AddCombo( class'UTPad'.static.SlotName( i ), BindHelp );
		FillCommands( BindCombo[i] );
	}

	ControlOffset += 6;
	DefaultsButton = UWindowSmallButton( CreateControl( class'UWindowSmallButton', 10, ControlOffset, 64, 16 ) );
	DefaultsButton.SetText( DefaultsText );
	DefaultsButton.SetFont( F_Normal );
	DefaultsButton.SetHelpText( DefaultsHelp );
	ControlOffset += 26;

	DesiredWidth = 300;
	DesiredHeight = ControlOffset;
	LoadSettings();
}

function UWindowCheckbox AddCheck( string Text, string Help )
{
	local UWindowCheckbox C;

	C = UWindowCheckbox( CreateControl( class'UWindowCheckbox', 10, ControlOffset, 280, 1 ) );
	C.SetText( Text );
	C.SetHelpText( Help );
	C.SetFont( F_Normal );
	C.Align = TA_Left;
	ControlOffset += 20;
	return C;
}

function UWindowHSliderControl AddSlider( string Text, string Help, int Min, int Max )
{
	local UWindowHSliderControl S;

	S = UWindowHSliderControl( CreateControl( class'UWindowHSliderControl', 10, ControlOffset, 280, 1 ) );
	S.bNoSlidingNotify = True;
	S.SetRange( Min, Max, 1 );
	S.SetText( Text );
	S.SetHelpText( Help );
	S.SetFont( F_Normal );
	S.SliderWidth = 110;
	ControlOffset += 20;
	return S;
}

function UWindowComboControl AddCombo( string Text, string Help )
{
	local UWindowComboControl C;

	C = UWindowComboControl( CreateControl( class'UWindowComboControl', 10, ControlOffset, 280, 1 ) );
	C.SetText( Text );
	C.SetHelpText( Help );
	C.SetFont( F_Normal );
	C.SetEditable( False );
	C.EditBoxWidth = 130;
	ControlOffset += 20;
	return C;
}

function FillCommands( UWindowComboControl C )
{
	local int i;

	C.AddItem( NoneText, "" );
	for( i = 0; i < NUM_CMDS; i++ )
		if( Cmd[i] != "" )
			C.AddItem( CmdName[i], Cmd[i] );
}

function BeforePaint( Canvas C, float X, float Y )
{
	Super.BeforePaint( C, X, Y );
	if( Pad != None && Pad.bConnected )
		StatusLabel.SetText( StatusText $ " " $ Pad.PadName );
	else
		StatusLabel.SetText( NoPadText );
}

// the aim assist level the values make: 0 off, 1 low, 2 standard, 3 high, 4 custom
function int AimLevelOf()
{
	local UTPad T;
	local int i;

	if( Pad.AimAssist <= 0.0 )
		return 0;
	T = new(None) class'UTPad';
	for( i = 1; i < 4; i++ )
	{
		T.ApplyAimPreset( i );
		if( Abs( T.AimAssist - Pad.AimAssist ) < 0.006 && Abs( T.AimSlowdown - Pad.AimSlowdown ) < 0.006 && Abs( T.AimMagnetism - Pad.AimMagnetism ) < 0.006 )
			return i;
	}
	return 4;
}

function LoadSettings()
{
	local int i, k;

	if( Pad == None )
		return;
	bInitialized = False;
	EnableCheck.bChecked = Pad.bEnabled;
	InvertCheck.bChecked = Pad.bInvertY;
	RumbleCheck.bChecked = Pad.bRumble;
	RampCheck.bChecked = Pad.bLookRamp;
	LayoutCombo.SetSelectedIndex( Clamp( Pad.StickLayout, 0, 3 ) );
	LookSlider.SetValue( Clamp( int( Pad.LookSpeedYaw / 10 + 0.5 ), 6, 45 ) );
	CurveSlider.SetValue( Clamp( int( Pad.LookCurve * 10 + 0.5 ), 10, 30 ) );
	DeadSlider.SetValue( Clamp( int( Pad.RightDeadzone * 100 + 0.5 ), 5, 40 ) );
	LoadAim();
	for( i = 0; i < NUM_SLOTS; i++ )
	{
		k = BindCombo[i].FindItemIndex2( Pad.ButtonBind[i], True );
		if( k < 0 )
		{
			BindCombo[i].AddItem( Pad.ButtonBind[i], Pad.ButtonBind[i] );      // a command typed into User.ini by hand
			k = BindCombo[i].FindItemIndex2( Pad.ButtonBind[i], True );
		}
		BindCombo[i].SetSelectedIndex( Max( k, 0 ) );
	}
	bInitialized = True;
}

function LoadAim()
{
	local bool bWas;

	bWas = bInitialized; bInitialized = False;
	AimCombo.SetSelectedIndex( AimLevelOf() );
	AimStrength.SetValue( int( Pad.AimAssist * 100 + 0.5 ) );
	AimSlow.SetValue( int( Pad.AimSlowdown * 100 + 0.5 ) );
	AimPull.SetValue( int( Pad.AimMagnetism * 100 + 0.5 ) );
	bInitialized = bWas;
}

function Notify( UWindowDialogControl C, byte E )
{
	local int i;

	Super.Notify( C, E );
	if( !bInitialized || Pad == None )
		return;
	if( E == DE_Click && C == DefaultsButton )
	{
		Pad.ResetToDefaults();
		Pad.SaveConfig();
		LoadSettings();
		return;
	}
	if( E != DE_Change )
		return;
	switch( C )
	{
		case EnableCheck:
			Pad.bEnabled = EnableCheck.bChecked;
			Pad.ReleaseAll( GetPlayerOwner() );
			break;
		case InvertCheck:
			Pad.bInvertY = InvertCheck.bChecked;
			break;
		case RampCheck:
			Pad.bLookRamp = RampCheck.bChecked;
			break;
		case RumbleCheck:
			Pad.bRumble = RumbleCheck.bChecked;
			if( Pad.bRumble )
				Pad.Rumble( 0.5, 0.5, 0.25 );
			break;
		case LayoutCombo:
			Pad.StickLayout = LayoutCombo.GetSelectedIndex();
			break;
		case LookSlider:
			Pad.LookSpeedYaw = LookSlider.Value * 10;
			Pad.LookSpeedPitch = LookSlider.Value * 10 * 2 / 3;
			break;
		case CurveSlider:
			Pad.LookCurve = CurveSlider.Value / 10;
			break;
		case DeadSlider:
			Pad.RightDeadzone = DeadSlider.Value / 100;
			Pad.LeftDeadzone = FMax( 0.1, DeadSlider.Value / 100 + 0.05 );
			break;
		case AimCombo:
			if( AimCombo.GetSelectedIndex() < 4 )
			{
				Pad.ApplyAimPreset( AimCombo.GetSelectedIndex() );
				LoadAim();
			}
			break;
		case AimStrength:
			Pad.AimAssist = AimStrength.Value / 100;
			LoadAim();
			break;
		case AimSlow:
			Pad.AimSlowdown = AimSlow.Value / 100;
			LoadAim();
			break;
		case AimPull:
			Pad.AimMagnetism = AimPull.Value / 100;
			LoadAim();
			break;
		default:
			for( i = 0; i < NUM_SLOTS; i++ )
				if( C == BindCombo[i] )
					Pad.ButtonBind[i] = BindCombo[i].GetValue2();
	}
	Pad.SaveConfig();
}

defaultproperties
{
      StatusText="Gamepad:"
      NoPadText="No gamepad connected"
      EnableText="Use the gamepad"
      EnableHelp="Off: the pad is ignored."
      LayoutText="Sticks"
      LayoutHelp="Which stick moves and which looks."
      LayoutName(0)="Left moves, right looks"
      LayoutName(1)="Right moves, left looks"
      LayoutName(2)="Legacy (left: walk and turn)"
      LayoutName(3)="Legacy, mirrored"
      LookText="Look speed"
      LookHelp="How fast the look stick turns you at full tilt."
      InvertText="Invert look"
      InvertHelp="Push the look stick up to look down."
      CurveText="Look curve"
      CurveHelp="Left: the view follows the stick evenly. Right: finer aim near the centre."
      RampText="Turn faster at full tilt"
      RampHelp="Holding the look stick at its edge speeds the turn up."
      DeadText="Stick dead zone"
      DeadHelp="Stick travel ignored around the centre (raise it if the view drifts)."
      AimText="Aim assist"
      AimHelp="Slows and pulls the aim near enemies when you aim with the stick."
      AimLevel(0)="Off"
      AimLevel(1)="Low"
      AimLevel(2)="Standard"
      AimLevel(3)="High"
      AimLevel(4)="Custom"
      StrengthText="Aim assist strength"
      StrengthHelp="The whole effect: 0 is off."
      SlowText="Aim assist slowdown"
      SlowHelp="How much the stick slows while it crosses an enemy."
      PullText="Aim assist pull"
      PullHelp="How strongly the view follows an enemy while you aim."
      RumbleText="Vibration"
      RumbleHelp="The pad rumbles when you fire and when you are hit."
      BindHeaderText="Buttons"
      BindHelp="What this pad button does."
      DefaultsText="Defaults"
      DefaultsHelp="Every gamepad setting back to its default."
      NoneText="(nothing)"
      Cmd(0)="Fire"
      CmdName(0)="Fire"
      Cmd(1)="AltFire"
      CmdName(1)="Alt fire"
      Cmd(2)="Jump"
      CmdName(2)="Jump"
      Cmd(3)="Duck"
      CmdName(3)="Crouch"
      Cmd(4)="Walking"
      CmdName(4)="Walk"
      Cmd(5)="Strafe"
      CmdName(5)="Strafe"
      Cmd(6)="NextWeapon"
      CmdName(6)="Next weapon"
      Cmd(7)="PrevWeapon"
      CmdName(7)="Previous weapon"
      Cmd(8)="BestWeapon"
      CmdName(8)="Best weapon"
      Cmd(9)="Translocator"
      CmdName(9)="Translocator"
      Cmd(10)="ThrowWeapon"
      CmdName(10)="Throw weapon"
      Cmd(11)="FeignDeath"
      CmdName(11)="Feign death"
      Cmd(12)="InventoryActivate"
      CmdName(12)="Use item"
      Cmd(13)="InventoryNext"
      CmdName(13)="Next item"
      Cmd(14)="InventoryPrevious"
      CmdName(14)="Previous item"
      Cmd(15)="ShowScores"
      CmdName(15)="Scores"
      Cmd(16)="ShowMenu"
      CmdName(16)="Menu"
      Cmd(17)="SpeechMenuToggle"
      CmdName(17)="Voice menu"
      Cmd(18)="Taunt Wave"
      CmdName(18)="Taunt: wave"
      Cmd(19)="Taunt Victory1"
      CmdName(19)="Taunt: victory"
      Cmd(20)="Taunt Taunt1"
      CmdName(20)="Taunt: thrust"
      Cmd(21)="Talk"
      CmdName(21)="Say"
      Cmd(22)="TeamSay"
      CmdName(22)="Team say"
      Cmd(23)="CenterView"
      CmdName(23)="Center view"
      Cmd(24)="Look"
      CmdName(24)="Mouse look"
      Cmd(25)="ViewClass Pawn"
      CmdName(25)="View next player"
      Cmd(26)="Pause"
      CmdName(26)="Pause"
      Cmd(27)="Suicide"
      CmdName(27)="Suicide"
}
