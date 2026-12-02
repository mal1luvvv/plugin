# BeatSampler (VST3 for FL Studio)

## Easiest way to get the .vst3 (no software to install)
1. Create a free GitHub repository and upload everything from this folder (including the hidden .github folder).
2. Open the Actions tab -> "Build VST3 (Windows)" -> wait ~10 min.
3. Download the artifact "BeatSampler-VST3-Windows" (BeatSampler.vst3 + yt-dlp.exe).
4. Copy BeatSampler.vst3 to C:\Program Files\Common Files\VST3\
5. Put yt-dlp.exe and ffmpeg.exe into Music\BeatSampler\bin (ffmpeg from ffmpeg.org).
6. FL Studio: Options -> Manage plugins -> Find plugins. Add "BeatSampler" as an instrument.

## Local build
Install Visual Studio 2022 (Desktop C++), CMake, Git, then run build.bat

## Features
- link from YouTube (downloads wav 16 / wav 24 / mp3) or mp3/mp4/wav file by drop or "file..."
- bpm + key (+ camelot) for any source, repeated links load from the local library
- pitch -12..+12 st (duration stays), shows the new key
- auto slices on MIDI C1 and up; export slices; re-slice with sensitivity
- editor: drag on the wave to select a region, then trim / reverse / fade in / fade out; normalize; undo; loop
- drag the bottom zone into FL Studio (pitched wav is rendered)
- history list, settings (tool paths)
