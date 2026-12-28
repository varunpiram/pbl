"""Rebuild the optional domain catalog from a reviewed AdGuard services.json export."""
import hashlib
import json
from pathlib import Path
import re
import sys

source = Path(sys.argv[1]).read_bytes()
services = json.loads(source)["blocked_services"]
groups = {}
for service in services:
    # Only plain domain suffix rules. Never broaden wildcards, exact-only
    # names, TLDs or modifier rules into unconditional domain blocks.
    domains = set()
    for rule in service["rules"]:
        match = re.fullmatch(r"\|\|((?:[a-z0-9-]+\.)+[a-z]{2,})\^?", rule)
        if match:
            domains.add(match[1])
    if domains:
        groups[service["id"]] = sorted(domains)
output = Path(__file__).resolve().parents[1] / "assets/services/domains.txt"
with output.open("w") as file:
    print("# AdGuard HostlistsRegistry GPL-3.0, normalized by pbl", file=file)
    print("# services.json SHA256", hashlib.sha256(source).hexdigest(), file=file)
    for key, domains in sorted(groups.items()):
        print(key, *domains, file=file)
print(f"{len(groups)} service groups from {len(services)} definitions")
