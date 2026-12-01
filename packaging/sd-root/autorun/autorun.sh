#!/bin/sh
# sample-base v0.1.0 demos for the MPC Sample: starts them from
# autorun/sample-base once the stock app is up. Delete this autorun folder to uninstall.
D=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
/bin/sh "$D/sample-base/sd-boot.sh" "$D/sample-base" > /run/sample-base-sd.log 2>&1 || true
