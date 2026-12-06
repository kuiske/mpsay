# mpsay

Speak Finnish text to a WAV file with [Mikropuhe](https://luetus.nkl.fi/) (Timehouse Oy's Finnish
speech synthesizer) on Linux, without PulseAudio, a FIFO or a daemon.

The freeware Linux build of Mikropuhe is a daemon, `mikropuhed`, that reads text from a FIFO
and plays it through PulseAudio. `mpsay` instead loads the unmodified `mikropuhed` executable
as a library and drives its own `MikropuheClient` directly, collecting the audio into a WAV
file:

* glibc refuses to `dlopen()` PIE executables, so `mpsay` makes an in-memory copy (memfd) with
  the `DF_1_PIE` flag cleared and loads that;
* the internal functions (`Settings::init`, `MikropuheClient::init/setVoice/speak/getSampleRate`)
  are found through the executable's own `.symtab`;
* the engine looks for its files in `$HOME/.mikropuhe/res`, so `mpsay` runs it with a private
  temporary `$HOME` that links there to the resource directory (and removes it afterwards).

**This repository contains no Mikropuhe files.** Mikropuhe is provided free of charge for
non-commercial use by Näkövammaisten liitto ry; download it from them and check its terms.

## Quick start

On Debian/Ubuntu:

```
sudo apt install g++ make curl libpulse0
make demo        # builds mpsay, downloads Mikropuhe into ./mikropuhe, writes demo.wav
```

`make setup` does the same without the demo; `make mpsay` only builds the tool. The download
is checked against the sha256 of the known build (2022-04-27); if the tarball has since been
updated upstream, pass `MIKROPUHE_SHA256=` to skip the check. Mikropuhe can also be unpacked
by hand:

```
curl -O https://luetus.nkl.fi/ladattavat/mikropuhe-linux/mikropuhe.tar.gz
echo "2ceca60c145d77a916594fb037f65edc5c015fd907a9318763c36209318cfb61  mikropuhe.tar.gz" | sha256sum -c -
mkdir mikropuhe && tar xzf mikropuhe.tar.gz -C mikropuhe
```

Or with Docker (works on any host, including macOS, through amd64 emulation):

```
docker build --platform linux/amd64 -t mpsay .
docker run --rm --platform linux/amd64 mpsay -v mikko -o - "Hei, olen Mikko." > hei.wav
```

The image contains Mikropuhe, which may not be redistributed: don't push it to a public
registry.

`mikropuhed` links against PulseAudio's client library (`libpulse0`), so that needs to be
installed even though nothing is played and no PulseAudio server is needed.

## Usage

```
./mpsay -R mikropuhe/res -l                                   # list voices
./mpsay -R mikropuhe/res -v mikko -o hei.wav "Hei, olen Mikko."
echo "Tekstiä stdinistä." | ./mpsay -R mikropuhe/res -v saga -o saga.wav
./mpsay -R mikropuhe/res -v riku -r 8 -p -3 -o nopea.wav "Nopeampaa ja matalampaa."
```

Options: `-R DIR` resource directory (`*.pu5`, `*.tul`, `tulkkain.tfg`, `settings.ini`; default
`$MIKROPUHE_RES` or `./res`), `-b PATH` the `mikropuhed` executable (default `$MIKROPUHE_BIN`,
else `DIR/../mikropuhed`), `-v VOICE` (`.pu5` file name without extension; default from
`settings.ini`), `-o FILE` (mono 16-bit WAV, `-` for stdout), `-r N` speed and `-p N` pitch
(SAPI scale, -10…10), `-t` allow SAPI 5 / Mikropuhe tags in the text (otherwise `<` and `>`
are replaced with spaces), `-d` debug output, including the engine's own log.

Text is UTF-8 and converted to Windows-1252, the engine's encoding; characters outside it
become spaces. The sample rate depends on the voice (`mikko` and `riku` are 44.1 kHz, `saga`
and `petteri` 22.05 kHz).

## Notes

* Tested with the Linux build dated 2022-04-27 (`mikropuhed`, 373920 bytes). Other builds work
  as long as the symbols above are present.
* `speak()` is synchronous: the audio callback has received everything when it returns.
* The voices also ship in the Windows SAPI 5 package (`mp5sapi54.dll`); the files are the same.

## License

`mpsay` is released under the Zero-Clause BSD license (0BSD); see `LICENSE`. It is not
affiliated with Timehouse Oy or Näkövammaisten liitto ry.
