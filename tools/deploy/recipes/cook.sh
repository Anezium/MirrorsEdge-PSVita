# Everything that the package holds, from the game data and the tools of this commit. Nothing is copied from an earlier
# release: only FILMS comes ready, because the films do not depend on the commit. complete.py checks the result.
source $RECIPE/env.sh; L=$S/lzo
# The game data comes from a copy on the Linux disk. The Windows share needs a free block of 64 KB for each
# read, and a read fails (then "bad VTX1 mip entry") when the memory of WSL is in small pieces.
C=$COOK_DATA; mkdir -p $C/game/TdGame
rsync -a --exclude Movies $D/game/ $C/game/; rsync -a $D/sp00-vtex $D/plain $C/
# the cook walks these folders too: through the Windows share the walk fails ("cannot increment recursive directory iterator")
for l in game legacy/game legacy/sp00/game; do ln -sfn $C/game/TdGame/CookedPC $l/TdGame/CookedPC; done
rm -rf out lzo tutorial zone? graph/sp01b legacy/sp01_z0/{zone0,zone2,scene,alc3.sources} legacy/sp01_z2 legacy/alc00.sources; find legacy -name "*.amb" -delete
python3 "$RECIPE/relink.py" > relink.log 2>&1
test ! -e $O; mkdir -p $O/{plain,sp01_z0/plain,sp00,sp01_z2,sp01b}
mkdir -p $O/{audio,sp01_z0/audio,sp01_z2/audio,sp01b/audio,sp00/characters,sp01_z0/scene/characters,sp01b/characters}
for z in sp00 sp01_z0; do p=$T/$z/plain
 $H/amr_body_cook --packages "$p" --out "$p" --pack-id "$(cat "$p/me-boot.id")" >body-$z.log 2>&1
 out=$O/plain; [[ $z == sp01_z0 ]] && out=$O/sp01_z0/plain
 cp "$p"/*.amb "$p/me-boot.id" "$out/"; cp -al "$p"/*.upk "$out/"; done
# Edge bodies (AMB1) carry the core revision: one per package, made by this cook, or the release stops
for p in $O/plain $O/sp01_z0/plain; do u=$(ls $p/*.upk | wc -l); a=$(find $p -name "*.amb" -newer relink.log | wc -l); [ $a = $u ] || { echo "AMB1: $a blobs for $u packages in $p"; exit 1; }; done
echo bodies-ok
room() { while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-4}" ]; do sleep 1; done; }
# Each cook in the background is a job with its logs, in their order. gather waits for all of them and names the ones that failed,
# with the end of the log that such a job wrote last.
pids=(); declare -A logs
job() { pids+=($!); logs[$!]=$*; }
gather() { local p log rc=0; for p in "${pids[@]}"; do wait "$p" && continue; rc=1
  log=$(ls -t ${logs[$p]} 2>/dev/null | head -n 1 || true); echo "failed: ${log:-${logs[$p]}}"; [ -z "$log" ] || tail -n 3 "$log"; done
 pids=(); return $rc; }
# the languages of the card (env.sh). The converter of a player takes the one of the PC game when none is asked for
# (me_languages.py choose)
languages() { python3 "$SRC/tools/me_languages.py" "$@" --languages "$LANGUAGES"; }
VOICES=$(languages voices "$C/game"); LETTERS=$(languages letters "$C/game")
# the films of the story (docs/engine/rule-films-over-the-screen.md): 150 MB for one language. They do not depend on the commit:
# FILMS=<folder that me_cook_films.py made>; COOK_FILMS=<TdGame/Movies of the player> makes them here, with ffmpeg and ffprobe
if [ -n "${COOK_FILMS:-}" ]; then FILMS=$S/films
 python3 "$SRC/tools/me_cook_films.py" "$COOK_FILMS" "$FILMS" $VOICES --ffmpeg "${FFMPEG:-ffmpeg}" --ffprobe "${FFPROBE:-ffprobe}" >films.log 2>&1 || { tail -2 films.log; exit 1; }; fi
[ -n "${FILMS:-}" ] && [ -f "$FILMS/films.tsv" ] || { echo "no films: name FILMS or COOK_FILMS"; exit 1; }
cp -a "$FILMS" $O/films; echo films-ok
# the pictures of the films that televisions and computers show (docs/engine/rule-films-on-surfaces.md). They come from the player's
# packages and do not depend on the commit either: SCREENS=<folder that me_screen_frames.py made>, or ffmpeg makes them here
SCREENS=${SCREENS:-$D/screens}
if ! ls "$SCREENS"/*.frames >/dev/null 2>&1; then SCREENS=$S/screens
 python3 "$SRC/tools/me_screen_frames.py" "$SCREENS" "$T"/plain/*.upk --ffmpeg "${FFMPEG:-ffmpeg}" >screens.log 2>&1 || { tail -2 screens.log; exit 1; }; fi
echo screens-ok
# the bank of Flight has the plans of each zone
for l in $VOICES; do room; rm -rf $O/sp01b/audio/$l audio-$l
 ( $H/me_cook_audio "$C" "$S/audio-$l" --plain "$S/audio-plain" --loc "$S/audio-plain" --chapter sp01b --sets all --format vap --lang $l >audio-$l.log 2>&1
   mv audio-$l/$l $O/sp01b/audio/$l; echo audio-$l-ok ) & job audio-$l.log; done
 # The bank of the tutorial has the plan of its one zone.
 for l in $VOICES; do room; rm -rf $O/audio/$l tutorial-audio-$l
 ( $H/me_cook_audio "$T/sp00" "$S/tutorial-audio-$l" --loc "$S/audio-plain" --format vap --lang $l >tutorial-audio-$l.log 2>&1
   mkdir -p $O/audio; mv tutorial-audio-$l/$l $O/audio/$l; echo tutorial-audio-$l-ok ) & job tutorial-audio-$l.log; done
 # The two banks of the Edge have their plans from the same cook.
 for z in 0 2; do for l in $VOICES; do room; rm -rf $O/sp01_z$z/audio/$l edge-audio-$z-$l
 ( $H/me_cook_audio "$T" "$S/edge-audio-$z-$l" --levels "$T/sp01_z0/zone$z.levels" --loc "$T/loc" --format vap --lang $l >edge-audio-$z-$l.log 2>&1
   mkdir -p $O/sp01_z$z/audio; mv edge-audio-$z-$l/$l $O/sp01_z$z/audio/$l; echo edge-audio-$z-$l-ok ) & job edge-audio-$z-$l.log; done; done
# the pictures of the menus, from the player's packages of the interface; the scenes and their scripts are read as they are
room; ( rm -rf menus; mkdir menus; python3 "$SRC/tools/me_unpack.py" -o "$S/menus" $(ls $C/game/TdGame/CookedPC/{UI/*,EngineFonts,EngineResources}.upk | grep -vE "_(CHS|CHT|CZE|HUN|JPN|KOR|POL|RUS)") $C/game/TdGame/CookedPC/{IpDrv,Fp,TdMenuContent}.u \
    $(for l in $LETTERS; do echo "$C/game/TdGame/CookedPC/UI/UI_Fonts_Final_$l.upk"; done)
  for f in $C/plain/*.upk; do [ -e menus/${f##*/} ] || ln -s $f menus/; done  # last: never written through
  $L/me_cook_menus "$S/menus" "$C/game" "$O/menus.meup" $LETTERS
  # what me_menu_packages and MeTitle open (src/core/me_menus.cpp, me_title.cpp), beside the packages in plain
  python3 "$SRC/tools/me_unpack.py" -o "$S/menus" "$C/game/TdGame/CookedPC/Maps/Menu/TdMainMenu.me1"; mkdir -p $O/menus
  for n in EngineFonts DefaultUISkin UI_Fonts_Final UI_Skins TdUIResources TdUI TdUI_FrontEnd TdUI_InGame TdUI_InGame_Tutorial TdUI_Options UI_Fonts_PS3 UI_Menus \
    TdUI_FrontEnd_TimeTrial TdUIResources_CheckpointImages TdMenuContent TdMainMenu IpDrv Fp; do cp -L menus/$n.upk $O/menus/; done
  # the floor of the title map, with the samples that spare the console a full read of the packages
  rm -f title.sources; ME_ALC_SEED_OUT=$S/title.sources $H/me_cook_collision title "$C" "$O/menus:$C/plain" "$O/menus" && cp title.sources $O/menus/alc3.sources
  # the city behind the main menu (docs/engine/format-backdrop-map.md), one scene of 14 MB
  mkdir -p city/plain city/light-planes; for f in $C/plain/{Core,Engine,GameFramework,Ts,Tp,TdGame,TdSharedContent,TdSpContent}.upk $S/menus/TdMainMenu.upk; do ln -sfn $f city/plain/; done
  $L/me_sp01_cook "$C" "$S/city" --backdrop TdMainMenu --light 512 --max-diffuse 256 --only scene && mkdir -p $O/menus/city && cp city/tdmainmenu/E0/scene/*.{vsc,vsl,vtex} $O/menus/city/ ) >menus.log 2>&1 & job menus.log
room; ( $L/me_sp01_cook "$T" "$G" --chapter sp01b --set E0 --shared-textures --only boot,collision,scene --screens "$SCREENS" >zone0.log 2>&1; echo zone0-ok ) & job zone0.log
gather
# each zone cooks in its own input directory, because the cooks write their light planes there
for n in 1 2 3 4 5 6 7 8; do mkdir zone$n; ln -s $G/plain zone$n/plain; cp -al $G/texture-views zone$n/; done
for n in 1 2 3 4 5 6 7 8; do room; ( $L/me_sp01_cook "$T" "$S/zone$n" --chapter sp01b --set E$n --shared-textures --only boot,collision,scene --screens "$SCREENS" >zone$n.log 2>&1; echo zone$n-ok ) & job zone$n.log; done
gather
room; ( ME_ALC_SEED_OUT=$T/sp01_z0/alc3.sources $L/me_sp01_cook "$T" "$T" --zone all --max-diffuse 128 --only collision,scene >edge.log 2>&1
  cp -al $T/sp01_z0/{zone0,zone2,alc3.sources,zone*.levels} $O/sp01_z0/; cp -al $T/sp01_z0/scene/. $O/sp01_z0/scene/; cp -al $T/sp01_z2/{scene,zone2.levels} $O/sp01_z2/
  $H/me_pack_textures $O/sp01_z0/scene/Edge_p.vsc $O/sp01_z2/scene/Edge_Pt2.vsc >edgepack.log 2>&1; echo edge-ok ) & job edge.log edgepack.log
room; ( $L/me_cook_scene "$C" "$C/sp00-vtex" "$S/tutorial" >tutorial.log 2>&1
  $H/amr_scene_lod_build $S/tutorial/SP00.vsc $S/tutorial/source-map.csv $S/tutorial/SP00.vsc.vsl >tutorial-lod.log 2>&1
  $H/me_pack_textures $S/tutorial/SP00.vsc >tutorial-pack.log 2>&1
  ME_ALC_SEED_OUT=$T/alc00.sources $H/me_cook_collision "$T/sp00" "$O/sp00/collision" >sp00.log 2>&1
  cp $T/alc00.sources $O/sp00/collision/alc3.sources; cp -al $S/tutorial/. $O/sp00/; echo tutorial-ok ) & job tutorial.log tutorial-lod.log tutorial-pack.log sp00.log
gather
# The characters read the zone folders of this cook. Each folder has one writer at a time, and the order counts: --cast
# cuts two pictures of the tutorial to a quarter, and the plain call writes them whole.
people() { $L/me_cook_characters "$@"; }
E[0]=$G/sp01b/E0; for n in 1 2 3 4 5 6 7 8; do E[$n]=$S/zone$n/sp01b/E$n; done
room; ( c=$O/sp00/characters; { people --cast "$C" "$T/sp00" $c; mv $c/cast.tsv $c/cast-sp00.tsv; people "$C" $c; people --marks "$C" $c "$T/sp00"; } >characters-tutorial.log 2>&1; echo characters-tutorial-ok ) & job characters-tutorial.log
room; ( c=$O/sp01_z0/scene/characters; { people --sp01 "$T" "$T/sp01_z0" $c; people --cast "$T" "$T/sp01_z0" $c; mv $c/cast.tsv $c/cast-z0.tsv
  people --cast-list $c; people --marks "$T" $c "$T/sp01_z0"; } >characters-edge.log 2>&1; echo characters-edge-ok
  people --crowd "$T" $c "$T/sp01_z0" >pedestrians-edge.log 2>&1; echo pedestrians-edge-ok ) & job characters-edge.log pedestrians-edge.log
room; ( c=$O/sp01b/characters; { people --sp01 "$T" "$T/sp01_z0" $c
  for n in 0 1 2 3 4 5 6 7 8; do people --bots "$T" ${E[$n]} $c; people --cast "$T" ${E[$n]} $c; mv $c/cast.tsv $c/cast-F$n.tsv; done
  people --cast-list $c; people --marks "$T" $c "${E[@]}"; } >characters-flight.log 2>&1; echo characters-flight-ok
  people --crowd "$T" $c "${E[@]}" >pedestrians-flight.log 2>&1; echo pedestrians-flight-ok ) & job characters-flight.log pedestrians-flight.log
gather
# the texts, the letters and the captions; the captions stand in every bank, under the English voices where a language has none
banks=(); for d in audio sp01_z0/audio sp01_z2/audio sp01b/audio; do [ ! -d $O/$d ] || banks+=(--voices $O/$d); done
languages card "$C/game" "$O" --fonts "$S/menus" --captions "$L/me_cook_captions" "${banks[@]}" >languages.log 2>&1
# last: the collision files of this cook, so that the package takes none of another program
python3 "$RECIPE/signed.py" note "$H" "$S" relink.log
