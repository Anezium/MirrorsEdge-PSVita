# A package of one chapter, $CHAPTER, that goes on top of the release of the same commit ($BASE, its work folder): the way of cook.sh for
# the zones, the sounds and the people of a chapter whose levels come and go one by one, for a chapter of the table of the game.
source $RECIPE/env.sh; source $RECIPE/streamed.sh; L=$S/lzo; F=$O/$CHAPTER
ID=${CHAPTER^^}; X=$S/data
rm -rf out lzo graph data zone* audio-[A-Z]*; : > cook.started
python3 "$RECIPE/relink.py" me_sp01_cook me_cook_characters me_cook_captions > relink.log 2>&1
[ -x "$L/amr_scene_lod_build" ] || { echo "no amr_scene_lod_build beside me_sp01_cook: every scene cook needs it"; exit 1; }
mkdir -p $F $X/plain
# The part of the table of this chapter also goes on the card (src/vita/me_chapter_table.h).
python3 "$SRC/tools/me_chapter_table.py" $C/game/TdGame/CookedPC/Maps --table table.tsv > table.log 2>&1
awk -F'\t' -v id=$ID '$1=="chapter"{on=$2==id} on' table.tsv > $F/chapter.tsv; T=$F/chapter.tsv
zones=$(awk -F'\t' '$1=="chapter"{print $5}' $T); live=$(grep -c "^live" $T || true); [ "$zones" -gt 0 ]
ALL=$(for ((n=0;n<zones;n++)); do echo E$n; done; for ((n=0;n<live;n++)); do echo L$n; done)
python3 "$SRC/tools/me_sp01_graph.py" $C $G --chapter $CHAPTER > graph.log 2>&1
# the data root of the cooks: the game, the packages of the chapter, and those that all chapters share
ln -s $C/game $X/game; for f in $G/plain/*.upk $S/audio-plain/*.upk; do [ -e $X/plain/${f##*/} ] || ln -s $f $X/plain/; done
screen_films $X/plain/*.upk
echo inputs-ok zones $zones live $live
VOICES=$(languages voices "$C/game")
ZONE_OPTIONS="--chapters $T" BANK_OPTIONS="--chapters $T"
for l in $VOICES; do room; ( streamed_bank $ID "$X" $F/audio $l ) & job audio-$l.log; done
streamed_zones $ID "$X" "$G" $ALL
gather
# Everybody in a live set also stands in a zone, so the zones give the whole cast.
E=($G/$CHAPTER/E0 $(for ((n=1;n<zones;n++)); do echo $S/zone$n/$CHAPTER/E$n; done))
mkdir -p $F/characters; B=$BASE/stage/legacy  # Faith, the enemies and the weapons come from the first maps of the game, for every chapter
{ people --sp01 "$B" "$B/sp01_z0" $F/characters; streamed_cast "$X" $F/characters Z "${E[@]}"; 
  for z in "${E[@]}"; do people --check-weapons "$X" $z $F/characters; done; people --marks "$X" $F/characters "${E[@]}"; } >characters.log 2>&1; echo characters-ok
people --crowd "$X" $F/characters "${E[@]}" >pedestrians.log 2>&1; echo pedestrians-ok
languages card "$C/game" $S/card --captions "$L/me_cook_captions" --voices $F/audio >languages.log 2>&1
python3 "$RECIPE/signed.py" note "$H" "$S" cook.started
