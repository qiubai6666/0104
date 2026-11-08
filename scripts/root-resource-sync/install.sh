#!/bin/sh
# Run on the existing Debian host; no extra OpenList process or GitHub repository.
set -eu

fail() { printf '%s\n' "$1" >&2; exit 1; }
[ "$(id -u)" -eq 0 ] || fail 'Run with sudo on the Debian server.'
command -v python3 >/dev/null || fail 'Install Python 3.11+: apt install python3'
command -v openssl >/dev/null || fail 'Install OpenSSL: apt install openssl'
command -v systemctl >/dev/null || fail 'A Debian host running systemd is required.'
python3 -c 'import sys;sys.exit(0 if sys.version_info >= (3,11) else 1)' || fail 'Python 3.11+ is required.'

install_root=/opt/orange-root-sync
config_root=/etc/orange-root-sync
state_root=/var/lib/orange-root-sync
public_root=/srv/orange-root-resources
operation=${1:-install}
source_root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)

run_check() {
    systemd-run --quiet --wait --pipe --collect --unit="root-resource-check-$(date +%s)" \
        --property=User=orange-root-sync --property=Group=orange-root-sync \
        --property=EnvironmentFile="$config_root/credentials.env" --property=UMask=0077 \
        /usr/bin/python3 -B "$install_root/sync.py" check --config "$config_root/config.json" --roundtrip
}

case "$operation" in
install)
    for destination in "$install_root" "$config_root" "$state_root" "$public_root"; do
        [ ! -L "$destination" ] || fail 'Refusing a symlink installation directory.'
    done
    id orange-root-sync >/dev/null 2>&1 || useradd --system --home-dir "$state_root" --shell /usr/sbin/nologin orange-root-sync
    install -d -m 0755 "$install_root"
    install -d -m 0750 -o root -g orange-root-sync "$config_root"
    install -d -m 0700 -o orange-root-sync -g orange-root-sync "$state_root"
    install -d -m 0755 -o orange-root-sync -g orange-root-sync "$public_root"
    install -m 0755 "$source_root/sync.py" "$install_root/sync.py"
    [ -e "$config_root/config.json" ] || install -m 0640 -o root -g orange-root-sync "$source_root/config.example.json" "$config_root/config.json"
    [ -e "$config_root/credentials.env" ] || install -m 0600 -o root -g root "$source_root/credentials.env.example" "$config_root/credentials.env"
    install -m 0644 "$source_root/root-resource-sync.service" /etc/systemd/system/root-resource-sync.service
    install -m 0644 "$source_root/root-resource-sync.timer" /etc/systemd/system/root-resource-sync.timer
    systemctl daemon-reload
    printf '%s\n' 'Installed; the timer is not enabled yet.' \
        '1. Run this script with configure; public URLs are prompted and credentials stay hidden.' \
        '2. Add the existing OpenList local-files mount /root-resources -> /srv/orange-root-resources (public read only).' \
        '3. Create the cloud auto-resources folder and a restricted uploader; set its base path in config.json.' \
        '4. Run this script with check, then enable.'
    ;;
configure)
    systemctl stop root-resource-sync.timer
    sync_state=$(systemctl show --property=ActiveState --value root-resource-sync.service)
    case "$sync_state" in
        active|activating|deactivating|reloading)
            fail 'The timer is paused and synchronization is still running. Wait for it to finish, then rerun configure, check and enable.'
            ;;
        inactive|failed) ;;
        *) fail 'Cannot determine synchronization state. Inspect root-resource-sync.service before configuring.' ;;
    esac
    /usr/bin/python3 -B "$install_root/sync.py" configure --config "$config_root/config.json"
    if [ ! -e "$state_root/keys/catalog-private.pem" ]; then
        runuser -u orange-root-sync -- /usr/bin/python3 -B "$install_root/sync.py" init --config "$config_root/config.json"
    fi
    printf '%s\n' 'Configuration saved; the timer remains paused. Set up the OpenList cloud folder/local mount, then run install.sh check and install.sh enable to resume hourly updates.'
    ;;
init)
    runuser -u orange-root-sync -- /usr/bin/python3 -B "$install_root/sync.py" init --config "$config_root/config.json"
    ;;
check)
    run_check
    ;;
enable)
    # The marker records the effective config; a successful check for an old URL/base path is insufficient.
    /usr/bin/python3 -B - "$config_root/config.json" "$state_root/chain-check.json" <<'PY'
import hashlib,json,pathlib,sys
config=json.loads(pathlib.Path(sys.argv[1]).read_text())
for key in ('stateDirectory','catalogDirectory'):
    path=pathlib.Path(config[key]); config[key]=str(path.resolve() if path.is_absolute() else (pathlib.Path(sys.argv[1]).parent/path).resolve())
config['openlistUserBasePath']=config.get('openlistUserBasePath','/A秋白工作室/Root管理器/auto-resources').rstrip('/') or '/'
try: marker=json.loads(pathlib.Path(sys.argv[2]).read_text())
except (OSError,ValueError): sys.exit('Run the round-trip check before enabling the timer.')
digest=hashlib.sha256(json.dumps(config,ensure_ascii=False,sort_keys=True,separators=(',',':'),allow_nan=False).encode()).hexdigest()
if marker.get('configSha256') != digest: sys.exit('Configuration changed; run the round-trip check again.')
PY
    systemctl start root-resource-sync.service
    systemctl enable --now root-resource-sync.timer
    printf '%s\n' 'Synchronization succeeded and the hourly timer is enabled.' \
        'Copy /srv/orange-root-resources/root-resource-config.json once into the OrangeToolsApp directory.'
    ;;
*) fail 'Usage: install.sh [install|configure|init|check|enable]' ;;
esac
