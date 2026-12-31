#!/usr/bin/env python3
"""Writes sdroot/system/tls/cacert.pem, Mozilla's trusted roots, from the certifi package.

usage: pip install -U certifi && gen_cacerts.py > sdroot/system/tls/cacert.pem
"""

import re

import certifi

with open(certifi.where(), encoding="utf-8") as f:
    text = f.read()
print(f"# Mozilla's trusted root certificates, from certifi {certifi.__version__} (MPL 2.0),")
print("# written by scripts/gen_cacerts.py.")
pattern = r'# Label: "([^"]*)"\n.*?(-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----)'
certs = re.findall(pattern, text, re.S)
assert len(certs) == text.count("-----BEGIN CERTIFICATE-----"), "certifi's layout has changed"
for label, pem in certs:
    print(f"\n# {label.encode('ascii', 'replace').decode()}\n{pem}")
