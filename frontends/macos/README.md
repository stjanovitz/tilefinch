# macOS frontend

Build the [shared desktop app](../README.md) against SDL3. If needed, point
CMake at the package prefix with `-DCMAKE_PREFIX_PATH=/path/to/sdl3-prefix`.
The build creates an app bundle with its fonts, licenses, and demo in
`Contents/Resources`; open it with Finder or `open`.

This is a development app bundle. It uses the engine library from the build
tree and your installed SDL3; it is not a standalone, signed distribution.
