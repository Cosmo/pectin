"""Only checksums from the verified 53baed0 update baseline."""
from tools.installer.core import payload

KERNEL = "8f7548fbcc90c8399996d4c09193ebb4353294fbe6abdce1674ffff053b92d16"
METAL = "883f9c373b0fd1064a7c54119ab1321802479d5f9775c3f7221374f63c60a58e"


def previous_manifest():
    """Only the five checksums from the booted 53baed0 SHA256SUMS."""
    hashes = {
        payload.KERNEL: KERNEL,
        payload.INFO: "4f4329937037351f35e430131903f7173a26f5f0daa649dfd1bbf26a834a007b",
        payload.DRIVER: METAL,
        payload.NOTICES: "fdcc79db189a7a71d9e30ea7677ee71a36993c22cb2cedd937dc446f8de7e320",
        payload.RESOURCES: "4d6e1d28fc0b25a7d75920d4728e864f332511f29fb1700eb37a2312ac443ada",
    }
    return "".join(f"{hashes[name]}  {name}\n" for name in payload.FILES).encode()


def matches(kernel):
    return payload.sha(kernel) == KERNEL
