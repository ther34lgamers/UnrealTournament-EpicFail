//=============================================================================
// UTPadSliderReadout: the value of a menu slider. UWindow's sliders show only a track and a thumb; this window, laid over one (a
// sibling in the same parent, put there by UTPadConsole.AddSliderReadouts), draws the slider's current value right after its label,
// in the label's own font, in blue (dark on a light skin, light on a dark one) so that it reads as the setting's value. It takes no
// mouse input (clicks and drags go through to the slider) and follows the slider's place and visibility every frame. It is the first
// of its parent's children (UTPadConsole sends it to the back), so it runs before its slider each frame: where a long label leaves no
// room for the value before the track, it shortens that slider's track (pages such as 469e's advanced renderer settings set the
// width every frame, which this then follows). Stock packages are not changed. (Until 2026-12-13 it drew the minimum, the maximum and the value under the track in a font of its own, made with
// Canvas.CreateFont at 7 units; on the Mac that font came out several times too large and the line overlapped the next rows.)
//=============================================================================
class UTPadSliderReadout extends UWindowWindow;

var UWindowHSliderControl Slider;
var float BaseWidth, LastWidth;   // the track's width as the page sets it, and the one set here (a long label shortens the track)

function bool CheckMousePassThrough( float X, float Y )
{
	return True;
}

// The places to show: the step's decimals (FloatStep 0.05: 2, 0.1: 1; whole steps: none; a continuous slider: 2 over a small range)
function int Decimals()
{
	local float F;
	local int D;

	if( Slider.FloatStep != 0 )
		F = Abs( Slider.FloatStep );
	else if( Slider.Step != 0 )
		return 0;
	else if( Slider.MaxValue - Slider.MinValue > 10 )
		return 0;
	else
		return 1;
	while( D < 3 && Abs( F - float(int(F + 0.0001)) ) > 0.0001 )
	{
		F *= 10;
		D++;
	}
	return D;
}

static function string Num( float V, int D )
{
	local int i, p, Whole, Frac;
	local string S, F;

	p = 1;
	for( i = 0; i < D; i++ )
		p *= 10;
	i = int( Abs(V) * p + 0.5 );
	Whole = i / p;                       // (assigned to ints: UnrealScript's / and % give floats)
	Frac = i - Whole * p;
	S = string( Whole );
	if( D > 0 )
	{
		F = string( Frac );
		while( Len(F) < D )
			F = "0" $ F;
		S = S $ "." $ F;
	}
	if( V < 0 && i > 0 )
		S = "-" $ S;
	return S;
}

function Font LabelFont()
{
	if( Slider.Font >= 0 && Slider.Font < ArrayCount(Root.Fonts) && Root.Fonts[Slider.Font] != None )
		return Root.Fonts[Slider.Font];
	return Root.Fonts[F_Normal];
}

function float Gap( Canvas C )
{
	local float W, H;

	TextSize( C, " ", W, H );
	return FMax( 4, W * 2 );
}

// the widest the value can get (its minimum, maximum and current text), so the track does not move while the value changes
function float ValueWidth( Canvas C, int D )
{
	local float W, H, M;

	TextSize( C, Num( Slider.MinValue, D ), M, H );
	TextSize( C, Num( Slider.MaxValue, D ), W, H );
	M = FMax( M, W );
	TextSize( C, Num( Slider.Value, D ), W, H );
	return FMax( M, W );
}

function BeforePaint( Canvas C, float X, float Y )
{
	local float W, H, Need, Want;

	Super.BeforePaint( C, X, Y );
	if( Slider == None || ParentWindow == None )
		return;
	WinLeft = Slider.WinLeft;
	WinTop = Slider.WinTop;
	WinWidth = FMax( 1, Slider.WinWidth );
	C.Font = LabelFont();
	TextSize( C, "0", W, H );
	WinHeight = FMax( Slider.WinHeight, Slider.TextY + H + 1 );   // (some pages make the slider 1 high and let it draw past that)
	if( Slider.Align != TA_Left || Slider.MaxValue <= Slider.MinValue )
		return;
	// the label, the value and their gaps before the track (a label at the left: the slider puts its text at 0)
	if( Slider.SliderWidth != LastWidth )
		BaseWidth = Slider.SliderWidth;
	W = 0;
	if( Slider.Text != "" )
		TextSize( C, Slider.Text, W, H );
	Need = W + Gap( C ) + ValueWidth( C, Decimals() ) + Gap( C );
	Want = FClamp( Slider.WinWidth - Need, FMin( BaseWidth, 40 ), BaseWidth );
	Slider.SliderWidth = Want;
	LastWidth = Want;
}

function Paint( Canvas C, float X, float Y )
{
	local float W, H, VW, VX, G;
	local string S;

	if( Slider == None || !Slider.bWindowVisible || Slider.MaxValue <= Slider.MinValue )
		return;
	C.Font = LabelFont();
	S = Num( Slider.Value, Decimals() );
	TextSize( C, S, VW, H );
	G = Gap( C );
	W = 0;
	if( Slider.Text != "" )
		TextSize( C, Slider.Text, W, H );
	if( Slider.Align == TA_Right )
		VX = FMax( Slider.SliderDrawX + Slider.SliderWidth + G, Slider.TextX - G - VW );   // the label right of the track: the value before it
	else if( Slider.Align == TA_Left )
		VX = W + G;
	else
		VX = Slider.TextX + W + G;
	if( int(Slider.TextColor.R) + int(Slider.TextColor.G) + int(Slider.TextColor.B) < 384 )
	{
		C.DrawColor.R = 0; C.DrawColor.G = 30; C.DrawColor.B = 150;
	}
	else
	{
		C.DrawColor.R = 150; C.DrawColor.G = 205; C.DrawColor.B = 255;
	}
	ClipText( C, VX, Slider.TextY, S );
	C.DrawColor.R = 255;
	C.DrawColor.G = 255;
	C.DrawColor.B = 255;
}
