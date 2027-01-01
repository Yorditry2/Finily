# Privacy Policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

## Data Collection and Network Behavior

Finily is an offline-first desktop application for Linux and Windows licensed under GPL-3.0.

- **No telemetry or tracking:** Finily does not collect, store, or transmit telemetry, analytics, crash reports, usage metrics, device identifiers, or advertising data.
- **No accounts or cloud storage:** Finily does not require an account and does not upload your notebooks, drawings, PDFs, or images to any remote server. All user files (`.finily` notebooks, imported PDFs, exported files, and application preferences) remain strictly on your local computer.
- **Offline ink & geometry processing:** Ink smoothing, shape recognition and LaTeX formula rendering run 100% locally on your device.

## Network Activity

Finily works offline. It connects to the internet only in these cases, always over HTTPS. None of them sends your notebooks, handwriting or any personal content. As with any download, the server receives your IP address and the app version.

- **Update checks** (versions downloaded from GitHub, not from the Microsoft Store): shortly after starting, Finily asks GitHub Releases whether a newer version exists. If you choose to install it, the installer is downloaded from GitHub and its SHA-256 checksum is verified before it runs. The Microsoft Store version does not do this; the Store handles its updates.
- **Finily's add-on shop:** the catalog and the items you pick are downloaded from GitHub.
- **Handwriting and formula recognition:** the first time you use it, the recognition models are downloaded from GitHub or Hugging Face. Recognition itself runs on your device.

## Contact

If you have questions regarding this privacy policy, please open an issue in the repository at <https://github.com/Yorditry2/Finily/issues>.
