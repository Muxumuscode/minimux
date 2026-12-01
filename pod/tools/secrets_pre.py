# PlatformIO pre-build step (public copy): the pod needs src/Secrets.h with
# your device token. Make it once, by hand; it is never committed.
Import("env")  # noqa: F821  (SCons)

from pathlib import Path

secrets = Path(env["PROJECT_DIR"]) / "src" / "Secrets.h"  # noqa: F821
if not secrets.exists():
    print(
        "\n*** MiniMux: src/Secrets.h is missing.\n"
        "    Copy src/Secrets.example.h to src/Secrets.h and put a long random\n"
        "    token in it. The same token goes on your brain Worker:\n"
        "        cd workers/pod-assistant && wrangler secret put POD_TOKEN\n"
    )
    env.Exit(1)  # noqa: F821
