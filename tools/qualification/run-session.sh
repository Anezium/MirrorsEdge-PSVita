#!/opt/homebrew/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
py=/opt/homebrew/bin/python3.12
run_arm() {
    local arm=$1
    nice -n 10 "$py" device.py run "$arm" 2>&1 | tee "evidence/$arm-driver.log"
    nice -n 10 "$py" summarize.py "$arm" > "evidence/$arm-validation.json"
    /opt/homebrew/bin/ffprobe -v error -show_entries stream=codec_type,width,height:format=duration \
        -of json "evidence/$arm.mp4" > "evidence/$arm-video.json"
}
./stage-after-backup.sh london 2>&1 | tee evidence/stage-london.log
run_arm boot-workers
run_arm london-alc3-bits
run_arm london-audio-threaded
./stage-after-backup.sh w1 2>&1 | tee evidence/stage-w1.log
for arm in w1-start w1-start-control w1-warm w1-reload w1-soak \
    ee-cycles-raw ee-cycles-bundle ee-overlap-raw ee-overlap-bundle \
    c1-natural c2-natural w1-memory c2-touch w1-particle-cook; do
    run_arm "$arm"
done
nice -n 10 "$py" summarize.py > evidence/qualification.json
