<p align="center">
  <img src="./assets/icons/scalable/apps/io.github.CrimsonOrg.CrimsonChat.svg" alt="Crimson Chat logo" width="128" height="128">
</p>

<h1 align="center">Crimson Chat</h1>
<p align="center">A modern, light-weight and native <a href="https://matrix.org">Matrix</a> client for Linux.<br>
Chat with friends and communities, without having to learn how Matrix works.</p>

<p align="center">
  <a href="https://gtk.org">
    <img src="https://img.shields.io/badge/Toolkit-GTK4-4a86cf?logo=gtk&logoColor=white" alt="GTK4">
  </a>
  <a href="https://gnome.pages.gitlab.gnome.org/libadwaita/">
    <img src="https://img.shields.io/badge/Style-libadwaita-3584e4?logo=gnome&logoColor=white" alt="libadwaita">
  </a>
  <a href="https://github.com/matrix-org/matrix-rust-sdk">
    <img src="https://img.shields.io/badge/Matrix-matrix--rust--sdk-c8102e?logo=matrix&logoColor=white" alt="matrix-rust-sdk">
  </a>
</p>

<p align="center">
  <a href="https://github.com/Crimson-Org/crimson-chat/releases/latest"><b>Download Here!</b></a>
</p>

<p align="center">
  <img src="./demo1.png" alt="Crimson Chat with a group chat open">
</p>

## Why

Most Matrix clients are made for power users. Crimson Chat is made for everyone else.\
You sign in and start chatting, and the technical parts stay out of the way.

## About

### A modern, familiar layout

It looks and works like the chat apps you already know, so everything is where you expect it.\
Supports both expanded and compact modes.

<p align="center">
  <img src="./demo2.png" alt="Crimson Chat in a small window" width="456">
</p>

### Friends and communities

One search finds your chats, people and public rooms.\
Your spaces are always one click away, along with the rooms in them that you can still join.

### Voice chats

Talk in any room or direct chat, show your camera or share your screen, also with friends who use another Matrix app.\
Background noise is taken out of your voice, and a small overlay shows who is talking while you play.

### Private without the hassle

Your private chats are encrypted from the start, and you never have to think about it!

### Multilingual

The app follows the language of your computer, or you pick another one in the settings.

### Stays in the tray

Close the window and the app stays in the tray, so you still get your messages.

## Building

You need a [C and C++ compiler](https://gcc.gnu.org/), [Clang](https://clang.llvm.org), [pkg-config](https://www.freedesktop.org/wiki/Software/pkg-config/), [Rust](https://rustup.rs) and the development files for [GTK4](https://gtk.org), [GTK4 Layer Shell](https://github.com/wmww/gtk4-layer-shell), [libadwaita](https://gnome.pages.gitlab.gnome.org/libadwaita/), [GtkSourceView](https://gitlab.gnome.org/GNOME/gtksourceview), [GStreamer](https://gstreamer.freedesktop.org), [PipeWire](https://pipewire.org), [SQLite](https://sqlite.org) and [Enchant](https://rrthomas.github.io/enchant/), and [gettext](https://www.gnu.org/software/gettext/) for the languages.\
Cameras and shared screens also need GStreamer's good plugins and its PipeWire plugin.

Steps:
 1. Clone using `git clone --recursive https://github.com/Crimson-Org/crimson-chat`
 2. Run `sh .crimson-build/run.sh`
