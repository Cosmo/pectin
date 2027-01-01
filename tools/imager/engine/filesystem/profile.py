"""Shared 26B131 paths and volume roles for creation and read-only inspection."""
TYPES = "System/Library/CoreServices/CoreTypes.bundle/Contents/Library/"
DRIVER = TYPES + "PectinMetal.bundle/Contents/MacOS/PectinMetal"
SYMLINK = b"com.apple.fs.symlink\0"
SETUP_DONE = "private/var/db/.AppleSetupDone"
OVERRIDES = "private/var/db/com.apple.xpc.launchd/disabled.plist"
SSHD = "com.openssh.sshd"
SYSTEM = {"Macintosh HD": 1, "Macintosh HD - Data": 0x40, "Preboot": 0x10, "VM": 8}
