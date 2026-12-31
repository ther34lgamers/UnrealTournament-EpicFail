# Is it an Unreal Tournament folder? Sourced by the app's start script (launch.sh) and, for --prepare, by the setup app
# (scripts/macos/ou-setup.sh), which checks the folder before it downloads anything.
GAME_HINT="System (with Botpack.u), Maps, Textures, Sounds, Music"
lower() { printf '%s' "$1" | tr '[:upper:]' '[:lower:]'; }
# ci <dir> <name>: every entry of <dir> named <name> in any case (a GOTY install has both Maps and maps)
ci() {
  local want e; want="$(lower "$2")"
  for e in "$1"/*; do [[ -e "$e" && "$(lower "$(basename "$e")")" == "$want" ]] && printf '%s\n' "$e"; done
}
# valid <dir>: an Unreal Tournament folder: Maps, Textures, Sounds and either System with Botpack.u (an install) or Maps with
# CityIntro.unr (OldUnreal's folder, which gets no System of the game's)
valid() {
  local d="${1%/}" sys maps
  [[ -d "$d" && -n "$(ci "$d" textures)" && -n "$(ci "$d" sounds)" ]] || return 1
  maps="$(ci "$d" maps | head -1)"; [[ -n "$maps" ]] || return 1
  sys="$(ci "$d" system | head -1)"
  [[ ( -n "$sys" && -n "$(ci "$sys" botpack.u)" ) || -n "$(ci "$d" maps | while IFS= read -r m; do ci "$m" cityintro.unr; done)" ]]
}
