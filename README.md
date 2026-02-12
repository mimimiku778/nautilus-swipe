# nautilus-swipe

**Chrome-style two-finger swipe navigation for GNOME Files (Nautilus)**

Swipe left to go back, swipe right to go forward — just like in a web browser.
A visual arrow indicator slides in from the window edge to show gesture progress.

https://github.com/user2/nautilus-swipe/assets/demo.gif

## The Problem

GNOME Files (Nautilus) 49+ doesn't support touchpad gestures for back/forward navigation.
Users must rely on Alt+Left/Right, mouse buttons, or the toolbar.
On modern laptops with precision touchpads, this feels like a missing feature — every web browser has had it for years.

## What It Does

| Gesture | Action | Visual feedback |
|---------|--------|-----------------|
| Two-finger swipe left | Navigate **back** | Arrow slides in from left edge |
| Two-finger swipe right | Navigate **forward** | Arrow slides in from right edge |

- Works with both **natural** and **traditional** scrolling
- Smooth animated indicator with color transition (gray → GNOME blue) as you swipe
- Drop shadow and fade-out animation on release
- No interference with normal vertical scrolling

## Requirements

- **GNOME 48+** with Nautilus 48+ (GTK4 + libadwaita)
- **Linux** with `/dev/uinput` support (all modern distros)
- **Build**: gcc, pkg-config, libgtk-4-dev, libadwaita-1-dev

## Installation

### Quick Install

```sh
git clone https://github.com/user2/nautilus-swipe.git
cd nautilus-swipe
./setup.sh
```

The setup script will:
1. Install build dependencies if missing
2. Configure `/dev/uinput` permissions (udev rule + `input` group)
3. Build the shared library
4. Install a wrapper script, `.desktop` override, and D-Bus service override

Close and reopen Nautilus to activate.

### Manual Build & Test

```sh
make
LD_PRELOAD=./libnautilus-swipe.so nautilus --new-window
```

With debug logging:

```sh
NAUTILUS_SWIPE_DEBUG=1 LD_PRELOAD=./libnautilus-swipe.so nautilus --new-window
```

### Uninstall

```sh
make uninstall
```

## How It Works

nautilus-swipe is an `LD_PRELOAD` shared library that augments Nautilus at runtime without modifying its source code.

### Architecture

```
                     LD_PRELOAD
                         │
           ┌─────────────▼──────────────┐
           │  g_application_run() hook   │
           │  (dlsym RTLD_NEXT)          │
           └─────────────┬──────────────┘
                         │ "window-added" signal
           ┌─────────────▼──────────────┐
           │  Per-window setup          │
           │  - GtkOverlay wrapper      │
           │  - Drawing area (indicator)│
           │  - Scroll controller       │
           └──┬──────────┬─────────────┘
              │          │
    ┌─────────▼───┐ ┌────▼──────────────┐
    │ Scroll      │ │ Cairo indicator   │
    │ events      │ │ (passthrough      │
    │ (capture    │ │  overlay)         │
    │  phase)     │ └────▲──────────────┘
    └─────────┬───┘      │ queue_draw
              │          │
    ┌─────────▼──────────┴──┐
    │ Gesture state machine │
    │ - Dead zone filter    │
    │ - Direction lock      │
    │ - Progress tracking   │
    └─────────┬─────────────┘
              │ threshold crossed
    ┌─────────▼─────────────┐
    │ /dev/uinput           │
    │ Alt+Left / Alt+Right  │
    └───────────────────────┘
```

### Step by Step

1. **Hook into startup** — Interposes `g_application_run()` via `dlsym(RTLD_NEXT)`.
   Only activates when the running application is `org.gnome.Nautilus`.

2. **Inject gesture controller** — For each new window, wraps the content widget in
   a `GtkOverlay` and attaches a `GtkEventControllerScroll` in **capture phase**
   to intercept scroll events before child widgets.

3. **Gesture detection** — Accumulates horizontal and vertical scroll displacement.
   A **dead zone** (10 px) filters jitter before committing to a direction.
   **Direction locking** prevents vertical scrolling from being mistaken for a swipe.

4. **Visual feedback** — Draws a circle + chevron arrow indicator at the window edge
   using Cairo. The indicator slides in, grows slightly, and transitions from gray to
   GNOME accent blue as progress increases. On release, it fades out with exponential
   decay animation synced to the frame clock.

5. **Navigate** — When the accumulated horizontal displacement exceeds the threshold
   (100 px), synthesizes `Alt+Left` or `Alt+Right` key events via `/dev/uinput`.

### Why uinput?

Nautilus 49 handles back/forward navigation using `GtkShortcutController` with
`GtkCallbackAction`. Unlike `GAction`-based shortcuts, these cannot be triggered
programmatically through GLib/GTK APIs — the only way to fire them is to generate
actual keyboard events that the shortcut controller can match.

## Tuning

Edit the constants at the top of `nautilus-swipe.c`:

| Constant | Default | Description |
|----------|---------|-------------|
| `SWIPE_THRESHOLD` | 100.0 | Pixels needed to trigger navigation |
| `DEAD_ZONE` | 10.0 | Pixels before direction is decided (noise filter) |
| `DIR_LOCK_RATIO` | 1.5 | Max vertical/horizontal ratio to accept as horizontal swipe |
| `INDICATOR_RADIUS` | 20.0 | Radius of the indicator circle |
| `INDICATOR_EDGE_PAD` | 16.0 | Gap between indicator and window edge at full progress |
| `ANIM_SPEED` | 0.25 | Exponential decay factor for release animation |

## License

[MIT](LICENSE)

---

# nautilus-swipe (日本語)

**Nautilus (GNOME ファイル) に Chrome ライクな二本指スワイプナビゲーションを追加**

二本指で左にスワイプすると「戻る」、右にスワイプすると「進む」。ブラウザと同じ操作感で、ウィンドウ端にスワイプ進捗を示す矢印インジケータがアニメーション付きで表示されます。

## 背景

GNOME Files (Nautilus) 49+ にはタッチパッドのスワイプジェスチャによる戻る/進むナビゲーションがありません。Alt+Left/Right やマウスボタン、ツールバーに頼る必要があります。精密タッチパッドを搭載した最近のノート PC では、ブラウザにはある操作がファイルマネージャにはないのは不便です。

## 機能

| ジェスチャ | 動作 | 視覚フィードバック |
|-----------|------|-----------------|
| 二本指で左スワイプ | **戻る** | 左端から矢印がスライドイン |
| 二本指で右スワイプ | **進む** | 右端から矢印がスライドイン |

- ナチュラルスクロール・従来型スクロールの両方に対応
- 灰色 → GNOME ブルーに色が変化するアニメーション付きインジケータ
- ドロップシャドウ・指数減衰によるフェードアウトアニメーション
- 通常の縦スクロールには干渉しない

## 必要環境

- **GNOME 48+** / Nautilus 48+ (GTK4 + libadwaita)
- **Linux** (`/dev/uinput` サポート — 一般的なディストリビューションはすべて対応)
- **ビルド**: gcc, pkg-config, libgtk-4-dev, libadwaita-1-dev

## インストール

```sh
git clone https://github.com/user2/nautilus-swipe.git
cd nautilus-swipe
./setup.sh
```

setup.sh は以下を自動実行します:

1. 不足している依存パッケージのインストール
2. `/dev/uinput` の権限設定 (udev ルール作成 + `input` グループ追加)
3. 共有ライブラリのビルド
4. ラッパースクリプト・`.desktop` / D-Bus サービスのオーバーライド作成

インストール後、Nautilus を閉じて再度開くと反映されます。

### 手動ビルド＆テスト

```sh
make
LD_PRELOAD=./libnautilus-swipe.so nautilus --new-window
```

デバッグログ付き:

```sh
NAUTILUS_SWIPE_DEBUG=1 LD_PRELOAD=./libnautilus-swipe.so nautilus --new-window
```

### アンインストール

```sh
make uninstall
```

## 仕組み

nautilus-swipe は `LD_PRELOAD` 共有ライブラリで、Nautilus のソースコードを変更せずにランタイムで機能を追加します。

1. **起動フック** — `dlsym(RTLD_NEXT)` で `g_application_run()` をインターポーズ。アプリ ID が `org.gnome.Nautilus` の場合のみ有効化。
2. **ジェスチャコントローラ注入** — 各ウィンドウのコンテンツを `GtkOverlay` でラップし、**キャプチャフェーズ**の `GtkEventControllerScroll` を追加。子ウィジェットより先にスクロールイベントを取得。
3. **ジェスチャ検出** — 水平・垂直方向のスクロール変位を蓄積。**デッドゾーン** (10 px) でジッタを除去し、**方向ロック**で縦スクロールとの誤判定を防止。
4. **視覚フィードバック** — Cairo で円＋シェブロン矢印をウィンドウ端に描画。進捗に応じてスライドイン、サイズ微増、色変化。リリース時はフレームクロック同期の指数減衰アニメーションでフェードアウト。
5. **ナビゲーション実行** — 水平変位が閾値 (100 px) を超えたら、`/dev/uinput` 経由で `Alt+Left` / `Alt+Right` キーイベントを合成。

### なぜ uinput が必要か

Nautilus 49 は戻る/進むを `GtkShortcutController` + `GtkCallbackAction` で処理しており、`GAction` のように GLib/GTK API からプログラム的にトリガーできません。実際のキーボードイベントを生成する必要があるため、`/dev/uinput` を使用しています。

## チューニング

`nautilus-swipe.c` 先頭の定数を編集してください:

| 定数 | デフォルト | 説明 |
|------|-----------|------|
| `SWIPE_THRESHOLD` | 100.0 | ナビゲーション発火に必要なピクセル数 |
| `DEAD_ZONE` | 10.0 | 方向決定前のノイズフィルタ (px) |
| `DIR_LOCK_RATIO` | 1.5 | 水平スワイプと判定する縦横比の上限 |
| `INDICATOR_RADIUS` | 20.0 | インジケータ円の半径 |
| `INDICATOR_EDGE_PAD` | 16.0 | 最大進捗時のインジケータとウィンドウ端の距離 |
| `ANIM_SPEED` | 0.25 | リリースアニメーションの減衰係数 |

## ライセンス

[MIT](LICENSE)
