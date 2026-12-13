# Interface technology: Tauri, Electron, Avalonia, WPF

Chosen: **Avalonia 11 on .NET 10**. Legend: **[M]** measured on this machine, **[P]** known from published material
(not re-measured here), **[A]** judgement.

| | Tauri 2 | Electron | Avalonia 11 | WPF |
|---|---|---|---|---|
| Toolchain here | Needs Rust and the MSVC build tools. Neither is installed (`cargo`, `rustc`, `link.exe`, `cl.exe` not found) **[M]** | Node 24 is installed **[M]**; npm packages would have to be downloaded | .NET SDK 10.0.404 installed **[M]**; same stack as the sibling Soundscape tool | Same SDK **[M]** |
| Memory, idle | Small: uses the system WebView2, no bundled browser **[P]** | Largest: a bundled Chromium, commonly well above 100 MB for an empty window **[P]** | 148-149 MB working set, empty window, Debug build, GL initialised **[M]** (a Release build was not measured) | Similar to Avalonia on the same runtime **[P]** |
| Start-up | Fast **[P]** | Slower: has to start a browser **[P]** | 1.3-1.8 s from process start to a visible window, Debug build, warm disk **[M]** | Similar to Avalonia **[P]** |
| Map viewer with 2 M triangles | WebGL in a WebView: possible, but geometry has to cross the JS boundary **[A]** | Same as Tauri **[A]** | Raw OpenGL (ANGLE) from C#, one static VBO. Worked with 2,000,082 triangles and 19,881 areas; the window stayed responsive. Memory with that map loaded was 570-630 MB **[M]**. Frame rate was **not** measured | Needs a D3D host or a third-party GL control **[A]** |
| Talking to the C core | Rust shell, the core is a child process **[A]** | Node child process **[A]** | `System.Diagnostics.Process`, JSON lines on stdout, `cancel` on stdin. Tested with a fake core **[M]** | Same as Avalonia **[A]** |
| Distribution | Small installer, needs WebView2 **[P]** | Big (browser inside) **[P]** | Self-contained publish or framework-dependent; no browser; not measured here | Windows only **[P]** |
| Portability | Windows, macOS, Linux **[P]** | Windows, macOS, Linux **[P]** | Windows, macOS, Linux **[P]** | Windows only **[P]** |
| Headless UI tests | Browser tooling | Browser tooling | `Avalonia.Headless` renders the real window to PNG **[M]**; GL is not available headless, so 3D is checked by running the app | Needs an STA thread and a desktop |

## Why Avalonia

1. Tauri is out because its toolchain is not installed, and installing MSVC and Rust only for a front end is a cost
   with no gain for a tool whose heavy work is in C.
2. Electron is able to do the job but carries a whole browser for a window with forms, a log and one canvas.
3. WPF would be fine on Windows, but gives no path to Linux (where Source dedicated servers live) and has no built-in
   OpenGL surface.
4. Avalonia gives a native-feeling window, its own 2D drawing for the top view, an OpenGL surface for the 3D view,
   headless rendering for tests, and the same libraries (CommunityToolkit.Mvvm, Fluent theme, Inter font) the Soundscape
   tool already uses.

## Cost accepted

- The runtime adds tens of MB to a self-contained build (not measured).
- OpenGL goes through ANGLE on Windows; on a machine without a usable driver the 3D view reports "3D unavailable" and
  the 2D view keeps working.
- The map reaches the UI through a `.nmview` file, not shared memory (see `architecture.md`).
