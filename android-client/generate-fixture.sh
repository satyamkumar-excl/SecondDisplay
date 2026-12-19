#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p src/main/assets
ffmpeg -v error -y -f lavfi -i testsrc2=size=2000x1200:rate=60 -frames:v 600 -an -c:v libx264 -threads 4 -preset veryfast -profile:v high -level:v 5.1 -pix_fmt yuv420p -b:v 6M -maxrate 8M -bufsize 8M -bf 0 -g 60 -movflags +faststart src/main/assets/target.mp4
