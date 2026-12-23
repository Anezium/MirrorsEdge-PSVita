# the cooked scenes against the captures of the PC game; the exceptions are known debt
source $RECIPE/env.sh; I=$SRC/tools/image_check
$H/me_image_check --scenes $O/sp01b --captures $D/pc-oracle/captures/flight_office --cameras $I/flight_office.tsv --exceptions $I/flight_office_exceptions.tsv --report $WORK/image.tsv
