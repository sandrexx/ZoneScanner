# Zone Scanner

An app for the Radtel RT-950 Pro with the CEC Dock firmware by KD8CEC. It searches the memory channels of the zones you mark and
stops where somebody talks. It stays there until you press #, so you have time to answer.

- Mark zones with 1-0, or all of them with *
- Silent while it searches
- Stopped: S meter and dBm, tone, shift, power, how often the channel was heard
- PTT talks on that channel, with its own shift and tone. It does nothing while the app is searching
- UP / DOWN while searching: go back to a channel heard before
- Channels can be skipped for good. The radio's own channels are never changed

Transmitting needs an amateur radio licence, or a radio approved for that service.

## Build

Needs the CEC Dock SDK (https://github.com/phdlee/RT950-DockSDK) and the Arm GNU toolchain. Set the path of the SDK in the last
line of the `Makefile`, then run `make`: the package is `build/zonescanner.cpk`. `make EXTRA_CFLAGS=-DITA` builds it with Italian texts.

## Licence

GNU General Public License version 3, see `LICENSE`.

IZ8UYT Sandro
