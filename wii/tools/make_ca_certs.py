#!/usr/bin/env python3
"""Writes ca_certs.h: the certificate authorities the Wii trusts.

Usage: make_ca_certs.py OUTPUT [EXTRA.pem ...]

Takes the big public authorities from this computer's own list (Debian and
Ubuntu's ca-certificates package). Checking the full list would slow down every
connection on the Wii.
"""
import pathlib
import sys

WANTED = ("DigiCert_", "GTS_Root", "GlobalSign_", "ISRG_Root", "Amazon_Root",
          "Baltimore_", "USERTrust_", "Starfield_", "Certainly_", "SSL.com_")

output, *extra = sys.argv[1:]
files = [p for p in sorted(pathlib.Path("/etc/ssl/certs").glob("*.pem"))
         if p.name.startswith(WANTED)]
if not files:
    sys.exit("No certificates found. Install the ca-certificates package.")
text = "".join(p.read_text().strip() + "\n" for p in files + [pathlib.Path(e) for e in extra])
lines = "\n".join(f'\t"{line}\\n"' for line in text.splitlines())
pathlib.Path(output).write_text(
    f"// Made by tools/make_ca_certs.py from {len(files) + len(extra)} certificates.\n"
    f"static const char ca_certs[] =\n{lines};\n")
print(f"{len(files) + len(extra)} certificates, {len(text) // 1024} KB")
