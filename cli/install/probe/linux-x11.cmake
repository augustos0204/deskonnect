# The native build consumes X11_xkbfile_FOUND. Discover it explicitly when
# configuring the packaged source, including with Qt SDKs that omit this lookup.
find_package(X11 REQUIRED COMPONENTS xkbfile Xtst)
