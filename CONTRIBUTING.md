# Contributing to Tiny Hat

Tiny Hat is a small, modern Linux distro for retro gaming and retro game development. It runs in under 500 MB of RAM from a USB stick under 1 GB. Every contribution should pull in that direction.

### Welcome

* Bug fixes, especially with a root cause found and fixed properly.
* Performance and size improvements.
* Better hardware support, within reason.
* Improvements to the first five minutes of using Tiny Hat.

### Ask in an issue first

* New packages. Explain who uses the package, why, and what it costs in RAM and disk. Pull requests that only add packages will be closed.
* New features and larger changes.

### Out of scope

* Anything that needs SDL1, SDL2, GTK2, GTK3, Qt, perl, python, java and X11/Xorg.
* Anything that makes Tiny Hat larger or slower without a clear benefit for retro gaming or game development.

Prefer Wayland, SDL3, GTK4, C, bash and tinyshell. Keep changes small and focused, and ideally test them in QEMU before opening a pull request.

### AI/LLM use

Using AI, like a Qwen3.8 running locally, is perfectly fine, as long as you have read the code, can understand the code and have tested the code.

Approximately the same guidelines as for Go applies: https://go.dev/blog/llm-era
