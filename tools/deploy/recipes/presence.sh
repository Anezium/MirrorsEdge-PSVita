source $RECIPE/env.sh; cd $SRC/tools/presence_check
python3 presence_check.py --pc $D/pc-oracle/captures/presence/office.drawn.tsv --exceptions flight_office_exceptions.tsv --scene $O/sp01b/E2/scene $O/sp01b/E3/scene --characters $O/sp01b/characters --reports ~/wave4/casts/F2
