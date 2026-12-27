#!/bin/sh
# The Microsoft Store screenshots (1920x1080), made from the Release build. Run from this folder, so the title bar shows
# only the file name. intro.py and peak_fitting.py are copied from examples/ (peak_fitting needs Python with NumPy and SciPy).
set -e
M=${MANIMCPP:-../../../build/Release/manimcpp.exe}
cp ../../../examples/intro.py ../../../examples/peak_fitting.py .
"$M" --screenshot 1_area.png    --size 1920x1080 --time 9.5 --select integral area.py
"$M" --screenshot 2_surface.png --size 1920x1080 --time 6.5 --select 4:0 surface.py
"$M" --screenshot 3_intro.png   --size 1920x1080 --time 6   --select star intro.py
"$M" --screenshot 4_peaks.png   --size 1920x1080 --time 26  peak_fitting.py
rm -rf intro.py peak_fitting.py manimcpp_import media
