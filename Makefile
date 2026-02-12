CC      = gcc
CFLAGS  = -shared -fPIC -O2 -Wall -Wextra \
          $(shell pkg-config --cflags gtk4 libadwaita-1)
LDFLAGS = -ldl -lm $(shell pkg-config --libs gtk4 libadwaita-1)
TARGET  = libnautilus-swipe.so
SRC     = nautilus-swipe.c

LIB_DIR ?= /usr/local/lib/$(shell gcc -dumpmachine 2>/dev/null || echo x86_64-linux-gnu)

DESKTOP_SRC  = /usr/share/applications/org.gnome.Nautilus.desktop
DESKTOP_DEST = $(HOME)/.local/share/applications/org.gnome.Nautilus.desktop

DBUS_SRC  = /usr/share/dbus-1/services/org.gnome.Nautilus.service
DBUS_DEST = $(HOME)/.local/share/dbus-1/services/org.gnome.Nautilus.service

.PHONY: all install uninstall clean test

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

test: $(TARGET)
	@echo "=== Launching Nautilus with swipe gesture support ==="
	NAUTILUS_SWIPE_DEBUG=1 LD_PRELOAD=./$(TARGET) nautilus --new-window &

install: $(TARGET)
	@# Install library (atomic replace)
	sudo mkdir -p $(LIB_DIR)
	sudo cp $(TARGET) $(LIB_DIR)/$(TARGET).tmp
	sudo chmod 644 $(LIB_DIR)/$(TARGET).tmp
	sudo mv $(LIB_DIR)/$(TARGET).tmp $(LIB_DIR)/$(TARGET)
	@echo "Installed $(LIB_DIR)/$(TARGET)"
	@# Create .desktop override
	@mkdir -p $(HOME)/.local/share/applications
	@if [ -f $(DESKTOP_SRC) ]; then \
		sed 's|^Exec=nautilus|Exec=env LD_PRELOAD=$(LIB_DIR)/$(TARGET) nautilus|' \
			$(DESKTOP_SRC) > $(DESKTOP_DEST); \
		echo "Created $(DESKTOP_DEST)"; \
	else \
		echo "WARNING: $(DESKTOP_SRC) not found"; \
	fi
	@# Create D-Bus service override
	@mkdir -p $(HOME)/.local/share/dbus-1/services
	@if [ -f $(DBUS_SRC) ]; then \
		sed 's|^Exec=.*|Exec=env LD_PRELOAD=$(LIB_DIR)/$(TARGET) /usr/bin/nautilus --gapplication-service|' \
			$(DBUS_SRC) > $(DBUS_DEST); \
		echo "Created $(DBUS_DEST)"; \
	else \
		echo "WARNING: $(DBUS_SRC) not found"; \
	fi
	@echo ""
	@echo "Done. Close and reopen Nautilus to apply."

uninstall:
	sudo rm -f $(LIB_DIR)/$(TARGET)
	rm -f $(DESKTOP_DEST)
	rm -f $(DBUS_DEST)
	@echo "Uninstalled. Close and reopen Nautilus to revert."

clean:
	rm -f $(TARGET)
