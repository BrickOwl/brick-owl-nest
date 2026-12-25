## Brick Owl Nest

Brick Owl Nest is an offline inventory management tool for [Brick Owl](https://www.brickowl.com)
sellers, for Windows. A macOS version may follow later; there will be no Linux version.

Download the latest installer from the [releases page](https://github.com/BrickOwl/brick-owl-nest/releases/latest).
The app checks for updates there, too.

### Based on BrickStore

Brick Owl Nest is a fork of [BrickStore](https://github.com/rgriebl/brickstore), the BrickLink
offline management tool written by Robert Griebl. All credit for the original application goes to
him and the BrickStore contributors. Please do not report problems with Brick Owl Nest to the
BrickStore project.

### Features

- Works offline with the whole Brick Owl catalog and prices, which it downloads once a day
- Items are identified by their BOIDs, with Brick Owl colors and conditions
- Item pictures and set inventories come live from Brick Owl
- Brick Owl prices in the price guide
- Import your store inventory, edit it offline, and send the changes back to your store
- Download and import your store orders and purchases, and import wishlists
- Saves to its own `.nest` files, and can still open BrickStore and BrickLink files

### Building

Brick Owl Nest needs Qt 6.4.2 or newer and CMake 3.19 or newer. The Windows installer is built
with the *Windows Build* GitHub Actions workflow, which only runs when started by hand. Locally,
on Windows with Qt, MSVC and Inno Setup installed:

```bash
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target installer
```

The code also still builds on Linux, which is used for development only. The macOS build files
are kept, but unmaintained, for a possible macOS version.

### Catalog database

Brick Owl Nest works offline with a copy of the whole Brick Owl catalog, including the Brick Owl
prices for parts, minifigures and sets. The catalog database is only available through the
Brick Owl API, so the app needs the user's Brick Owl API key to download it:

1. The app calls `GET /v1/nest/nest_database_info` on the Brick Owl API, with the user's API key
   as `Authorization: Bearer <key>`.
2. The answer is the contents of `nest_database_info.json`, plus a `url` from which the app
   downloads `nest_database.enc`:

   ```json
   {
     "version": 13,
     "date": "2026-12-03T04:15:00Z",
     "size": 11584073,
     "sha512": "<hex SHA-512 of nest_database.enc>",
     "key": "<base64 key>",
     "url": "https://..."
   }
   ```

   `url` is either `https://api.brickowl.com/v1/nest/nest_database` (the app sends the API key
   there too) or a short-lived signed download link from the storage bucket (the app sends no API
   key to any host other than `brickowl.com`).
3. The app checks the size and SHA-512, loads the catalog database and keeps the file, with the
   key in the Windows Credential Manager.

The catalog database is built once a day from the Brick Owl API by Brick
Owl's catalog builder in a separate private repository. The builder compiles the catalog code of this
repository (`src/bricklink`, `src/utility` and `3rdparty`) at a fixed commit, with `BS_BACKEND`
defined, and adds the parts that only it needs: the Brick Owl API import, writing the database
(`Database::write()`). A change to the catalog format (`Database::Version`) needs
a new builder as well as a new app release.

### Releases

Start the *Windows Build* workflow with *Publish a release* ticked to publish the version in
`VERSION_NUMBER` as a GitHub release, with the installer attached. Before that, add the release to
`CHANGELOG.md` (the app shows its entry after an update) and merge everything into `main`.

### Microsoft Store

The Windows Build workflow also builds the Microsoft Store package (`Brick-Owl-Nest-Microsoft-Store`),
which is uploaded to Partner Center by hand. It is unsigned: the Store signs it. The package carries
the values Partner Center shows under *Product identity*, set in `windows/msix/generate-package.cmake`.
The Store ID is [9PH36S8XLVNV](https://apps.microsoft.com/detail/9PH36S8XLVNV). Bump
`VERSION_NUMBER` for every submission: the Store needs a higher version each time. Installed from
the Store, the app gets its updates from the Store and hides its own update check.

### Crash reports

Crash reporting via sentry.io is off in builds by default. Builds with `-DSENTRY=ON` also need
`-DSENTRY_DSN=<your DSN>`; the Windows Build workflow sends crash reports to Brick Owl's Sentry.
Users are asked before any report is sent.

## License

Brick Owl Nest is licensed under the
[GNU General Public License (GPL) version 3](https://www.gnu.org/licenses/gpl-3.0.html), like
BrickStore it is based on.

BrickStore is copyrighted &copy;2004-2026 by Robert Griebl. Changes for Brick Owl Nest are
copyrighted &copy;2026 by Brick Owl Ltd.

LEGO is a trademark of the LEGO group, which does not sponsor, authorize or endorse this software.
All other trademarks recognized.

## 3rd-Party Components

This project contains other open-source 3rd-party components under different licenses:
* assets/icons: see COPYING-ICONS and COPYING-FLAGS
* 3rdparty/minizip: ZLIB license
* 3rdparty/lzma: LGPL-2.1 license
* 3rdpath/qtwinextras: GPL-3 license
* 3rdpath/qtsingleapplication: BSD-3 license
* https://github.com/danvratil/qcoro: MIT license
* https://github.com/getsentry/sentry-native.git: MIT license
* https://github.com/FedoraQt/QAdwaitaDecorations.git: LGPL-2.1 license
