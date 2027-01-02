# The installer

Makes the image that `orchard install` writes, from a port's newest builds. The ports are the repositories
under [`devices/`](../devices/); each one's `port.toml` says where its builds are and what works.

The **Install image** workflow runs it. With `publish` on, its release is installed with:

```bash
orchard install https://github.com/GardenDroid/lineage-armv7/releases/download/TAG/index.toml
```

By hand:

```sh
python3 tools/images.py list
python3 tools/images.py fetch BOARD --output builds
python3 tools/make-image.py BOARD builds image --layer platform-apple-armv7.tar.gz
```

[What every other device could do](docs/devices.md) lists the theory for every iPhone, iPad and iPod touch
that Orchard knows. [How to port one](docs/porting.md).
