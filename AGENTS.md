# Working on MTG Tracker

Use this repository for source, tests and releases. The [board guide](WAVESHARE.md) covers the ESP-IDF build. The [Firmware tests workflow](.github/workflows/tests.yml) runs the target build, host tests and release checks without production credentials.

Build tracker features from reusable components. Share layout, gestures and text fitting across screens. Derive controls from their available space and data. The morphic keyboard gets suggestions, available keys and completions from the same option pool in every search context.

Keep formatting in the shared UI theme. Select a semantic role for section titles, names, numbers and summaries. All section titles use the same title rule for color, alignment and compact or expanded typography. Edit icons use the title ink. Keep component appearance in reusable theme helpers and screen-specific code focused on layout and interaction.

Follow the [release guide](docs/production.md) for an authorized publication. Keep source work on `main` or its development branches. The workflow appends encrypted packages and reservations to `firmware-vault` and publishes installer files to `gh-pages`. Preserve prior versions and keep private history, credentials, decrypted archives, device backups and identifying diagnostics out of the repository and logs.

Building and testing do not require a connected tracker. For work on an existing board, follow the [data-preserving procedures](docs/firmware-releases.md). The [local USB development helper](docs/development-usb.md) applies only before the first update on an eligible bench unit. The browser installer erases the entire board.
