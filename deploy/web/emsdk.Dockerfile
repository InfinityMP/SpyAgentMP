# Emscripten toolchain for the browser build, with the SDL2 and WebGL2 ports
# prebuilt (otherwise they are fetched on the first build, which needs network).
# Pinned: 7.0.1 is what every browser build so far was made and tested with.
#
#   docker build -t gemp-emsdk:7.0.1 - < deploy/web/emsdk.Dockerfile
FROM emscripten/emsdk:7.0.1
RUN embuilder build sdl2 libGL-webgl2-full_es3
