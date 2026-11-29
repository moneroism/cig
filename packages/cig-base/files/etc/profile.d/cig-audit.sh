# Layer 2: what the smoke audit at boot found (rc.init)
[ -f /run/cig/audit-problems ] &&
    echo "smoke audit at boot found problems: run smoke audit (root: /var/log/cig-audit.log)"
