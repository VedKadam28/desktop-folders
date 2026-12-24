# Desktop Folders

Folders for your Windows desktop that grow open right where they are. Click one, pick an app, and get on with it. No File Explorer window.

![A desktop folder growing open](docs/demo.gif)

## Install

1. Download `DesktopFolders-Setup.exe` from the [latest release](../../releases/latest).
2. Run it. It installs for your account only and needs no administrator rights.
3. A folder called "My folder" appears at the top right of your desktop. Drag icons onto it.

Needs 64-bit Windows 10 (version 1809 or later) or Windows 11.

**Windows may warn you first.** The app isn't code-signed, so SmartScreen can say it "protected your PC". Choose **More info**, then **Run anyway**, only if you downloaded it from this page. You can compare the file with `SHA256SUMS.txt` in the release, or [build it yourself](#build-it-yourself).

## Use

| To do this | Do this |
|---|---|
| Add icons | Drag them from the desktop onto a folder |
| Open a folder | Click it. Click anywhere else, or press Esc, to close it |
| Take an icon out | Drag it from the open folder to the desktop |
| Reorder | Drag an icon onto another one inside the open folder |
| Rename | Click the title of an open folder |
| Move a folder | Drag it while it's closed |
| Add, color or remove a folder | Right-click it |
| Stop it starting with Windows, or quit | Right-click any folder |

## Good to know

- **Your files stay real files.** They're kept in `C:\Users\<you>\DesktopFolders\<folder name>`, and moving them can be undone in Windows.
- **Files from anywhere other than the desktop** become shortcuts. The originals stay put.
- **Icons shared by all users of the PC** make Windows ask for permission when you move them.
- **This PC, Recycle Bin** and other special icons can't go in a folder.
- **It's light.** It does nothing until you click, drop something or change a file. It has no network code and collects nothing.

## Uninstall

Use **Settings > Apps > Installed apps**. The uninstaller offers to put your icons back on the desktop first.

## Build it yourself

You need a mingw-w64 compiler, plus [NSIS](https://nsis.sourceforge.io) for the installer. On Ubuntu, Debian or WSL:

```sh
sudo apt install g++-mingw-w64-x86-64 nsis
./build.sh
```

The results go in `build/`. Run `DesktopFolders-SelfTest.exe` on Windows to test your build. It works in its own temporary folders and writes `selftest_report.txt` beside itself.

## Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE)
