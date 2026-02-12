#!/usr/bin/env bash
# setup.sh — Build and install nautilus-swipe
#
# Adds Chrome-style two-finger horizontal swipe back/forward
# gesture with visual indicator to GNOME Files (Nautilus).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
LIB_DIR="/usr/local/lib/$(gcc -dumpmachine 2>/dev/null || echo x86_64-linux-gnu)"
TARGET="libnautilus-swipe.so"
WRAPPER="/usr/local/bin/nautilus-swipe-wrapper"

DESKTOP_SRC="/usr/share/applications/org.gnome.Nautilus.desktop"
DESKTOP_DEST="$HOME/.local/share/applications/org.gnome.Nautilus.desktop"

DBUS_SRC="/usr/share/dbus-1/services/org.gnome.Nautilus.service"
DBUS_DEST="$HOME/.local/share/dbus-1/services/org.gnome.Nautilus.service"

info()  { echo -e "\033[1;34m[INFO]\033[0m  $*"; }
ok()    { echo -e "\033[1;32m[OK]\033[0m    $*"; }
warn()  { echo -e "\033[1;33m[WARN]\033[0m  $*"; }

# ── Check and install dependencies ─────────────────
check_deps() {
    local missing=()
    command -v gcc &>/dev/null || missing+=(gcc)
    pkg-config --exists gtk4 2>/dev/null || missing+=(libgtk-4-dev)
    pkg-config --exists libadwaita-1 2>/dev/null || missing+=(libadwaita-1-dev)

    if [[ ${#missing[@]} -gt 0 ]]; then
        info "Installing missing packages: ${missing[*]}"
        sudo apt update -qq
        sudo apt install -y "${missing[@]}"
    fi
}

# ── Set up /dev/uinput permissions ─────────────────
UDEV_RULE="/etc/udev/rules.d/99-uinput.rules"

setup_uinput() {
    info "Setting up /dev/uinput permissions..."

    # Persistent udev rule
    if [[ ! -f "$UDEV_RULE" ]]; then
        echo 'KERNEL=="uinput", GROUP="input", MODE="0660"' \
            | sudo tee "$UDEV_RULE" > /dev/null
        sudo udevadm control --reload-rules
        sudo udevadm trigger /dev/uinput
        ok "udev rule created: $UDEV_RULE"
    else
        ok "udev rule already exists: $UDEV_RULE"
    fi

    # Add user to the input group
    if ! id -nG "$USER" | grep -qw input; then
        sudo usermod -aG input "$USER"
        ok "Added $USER to the input group"
        warn "Group change takes effect after logout/login"
        # Grant access for the current session via ACL
        sudo setfacl -m "u:$USER:rw" /dev/uinput
        ok "Temporary ACL set on /dev/uinput"
    else
        ok "$USER is already in the input group"
    fi
}

# ── Build ──────────────────────────────────────────
build() {
    info "Building..."
    cd "$SCRIPT_DIR"
    make clean
    make
    ok "Build complete: $TARGET"
}

# ── Install ────────────────────────────────────────
install_lib() {
    info "Installing library and wrapper..."

    # Library (atomic replace)
    sudo mkdir -p "$LIB_DIR"
    sudo cp "$SCRIPT_DIR/$TARGET" "$LIB_DIR/$TARGET.tmp"
    sudo chmod 644 "$LIB_DIR/$TARGET.tmp"
    sudo mv "$LIB_DIR/$TARGET.tmp" "$LIB_DIR/$TARGET"
    ok "Library: $LIB_DIR/$TARGET"

    # Wrapper script (substitute library path)
    sed "s|@@LIB_PATH@@|$LIB_DIR/$TARGET|g" "$SCRIPT_DIR/nautilus-swipe-wrapper.sh" \
        | sudo tee "$WRAPPER" > /dev/null
    sudo chmod 755 "$WRAPPER"
    ok "Wrapper: $WRAPPER"

    # .desktop override (for GUI/menu launches)
    mkdir -p "$(dirname "$DESKTOP_DEST")"
    if [[ -f "$DESKTOP_SRC" ]]; then
        sed "s|^Exec=nautilus|Exec=$WRAPPER|" \
            "$DESKTOP_SRC" > "$DESKTOP_DEST"
        ok ".desktop override: $DESKTOP_DEST"
    else
        warn "$DESKTOP_SRC not found"
    fi

    # D-Bus service override (for activation from other apps)
    mkdir -p "$(dirname "$DBUS_DEST")"
    if [[ -f "$DBUS_SRC" ]]; then
        sed "s|^Exec=.*|Exec=$WRAPPER --gapplication-service|" \
            "$DBUS_SRC" > "$DBUS_DEST"
        ok "D-Bus service override: $DBUS_DEST"
    else
        warn "$DBUS_SRC not found"
    fi
}

# ── Main ───────────────────────────────────────────
main() {
    echo ""
    echo "  nautilus-swipe — Chrome-style swipe navigation for Nautilus"
    echo ""
    info "Two-finger horizontal swipe to navigate back/forward"
    info "With Chrome-style visual indicator"
    echo ""

    check_deps
    setup_uinput
    build
    install_lib

    echo ""
    ok "Installation complete!"
    echo ""
    info "Test manually:"
    echo "  LD_PRELOAD=$LIB_DIR/$TARGET nautilus --new-window"
    echo ""
    info "Uninstall:"
    echo "  cd $SCRIPT_DIR && make uninstall"
    echo ""
    warn "Close and reopen Nautilus to apply."
    echo ""
}

main "$@"
