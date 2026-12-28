#!/bin/bash
# The window as pictures, in every state, at the three sizes of docs/DESIGN-PLAN.md. usage: [BUILD=folder] shots.sh OUTDIR (python3 with Pillow)
O=${1:?usage: shots.sh OUTDIR}; R=$(cd "$(dirname "$0")/../.." && pwd); mkdir -p "$O/home"; S=${BUILD:-$R/build}/app/thunder_perform_shot; W=$R/tests/fixtures/sine.flac
shot(){ n=$1; shift; for z in "desk 1280 800" "flat 843 543" "fold 475 694"; do set -- $z "$@"; k=$1 w=$2 h=$3; shift 3; $S --home $O/home --out $O/$k-$n.ppm --size $w $h "$@" >/dev/null || echo "FAILED $k-$n"; done; }
shot 4x4 --playing --seconds 3
shot play --grid 8 8 --playing --seconds 3
shot eq --grid 8 8 --playing --seconds 3 --eq
shot fx --grid 8 8 --playing --seconds 3 --fx
shot sends --grid 8 8 --playing --seconds 3 --sends
shot midi --grid 8 8 --midi
shot cue --grid 8 8 --cue
shot set --grid 8 8 --set-panel
shot edit --grid 8 8 --import $W --seconds 1.5
shot unsaved --grid 8 8 --playing --seconds 3 --unsaved
shot ask-open --grid 8 8 --playing --seconds 3 --ask-open
shot ask-quit --grid 8 8 --playing --seconds 3 --ask-quit
shot ask-phone --grid 8 8 --playing --seconds 3 --ask-open --one-set
shot ask-phone-saved --grid 8 8 --playing --seconds 3 --ask-open --one-set --saved
shot stems --grid 8 8 --stems x.thunder
shot queue --grid 8 8 --playing --seconds 3 --queue
shot queue4 --playing --seconds 3 --queue
shot miditags --grid 8 8 --midi --playing --seconds 3 --queue
shot queue-eq --grid 8 8 --playing --seconds 3 --queue --eq
shot pages --grid 8 40 --playing --seconds 3 --queue
shot bothpages --grid 32 40 --playing --seconds 3
python3 - "$O" <<'P'
import sys,glob,os
from PIL import Image
for f in glob.glob(sys.argv[1]+'/*.ppm'): Image.open(f).save(f[:-3]+'png'); os.remove(f)
P
ls $O
