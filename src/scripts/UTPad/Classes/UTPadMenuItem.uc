// Mod > Gamepad: the pad's settings (UTPadWindow).
class UTPadMenuItem extends UMenuModMenuItem;

function Execute()
{
	MenuItem.Owner.Root.CreateWindow( class'UTPadWindow', 30, 20, 330, 300 );
}

defaultproperties
{
	MenuCaption="&Gamepad"
	MenuHelp="Gamepad settings: sticks, buttons, aim assist, vibration."
}
