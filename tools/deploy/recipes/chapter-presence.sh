# the package of one chapter is whole, and its bodies and collision are of this program
source $RECIPE/env.sh; rc=0
python3 $RECIPE/complete.py --chapter $CHAPTER --survey $S/survey/chapters.tsv $O $(python3 $SRC/tools/me_languages.py voices $COOK_DATA/game --languages "$LANGUAGES") || rc=1
python3 $RECIPE/signed.py check $H $S $O || rc=1
exit $rc
