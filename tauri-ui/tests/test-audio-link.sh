#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
c++ -std=c++20 -fPIC -O2 "$here/audio_queue_test.cpp" $(pkg-config --cflags --libs Qt6Core) -o "$temp/queue"
"$temp/queue"
if pkg-config --exists libsrtp2; then
  srtp_flags=$(pkg-config --cflags --libs libsrtp2)
else
  deps="${DESKONNECT_BUILD_DIR:-$here/../../build/desktop}/_deps"
  srtp_flags="-I$deps/audio_srtp-src/include $deps/audio_srtp-build/library/libsrtp2.a"
fi
c++ -std=c++20 -fPIC "$here/audio_link_test.cpp" "$here/../native/audio/AudioLink.cpp" "$here/../native/audio/SrtpMedia.cpp" $srtp_flags \
  $(pkg-config --cflags --libs Qt6Network) -o "$temp/test"
openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=localhost \
  -keyout "$temp/key" -out "$temp/cert" 2>/dev/null
cat "$temp/key" "$temp/cert" > "$temp/pem"
for kind in microphone speaker; do
  for scenario in burst ok legacy pin token relay; do
    "$temp/test" "$temp/pem" "$here/audio_endpoint_fixture.py" "$kind" "$scenario"
  done
done
if [ "$(uname -s)" = Linux ] || [ "$(uname -s)" = Darwin ]; then
  cp "$here/audio_endpoint_fixture.py" "$temp/deskonnect-audio-endpoint"
  mkdir "$temp/bin"
  cat > "$temp/bin/pw-dump" <<'MOCK'
#!/bin/sh
echo '[{"type":"PipeWire:Interface:Node","info":{"props":{"media.class":"Audio/Source","node.name":"USB","object.serial":31}}}]'
MOCK
  chmod +x "$temp/bin/pw-dump"
  ln -s "$temp/bin/pw-dump" "$temp/bin/pw-cat"
  c++ -std=c++20 -fPIC "$here/audio_session_test.cpp" "$here/../native/audio/AudioSession.cpp" \
    "$here/../native/audio/AudioLink.cpp" "$here/../native/audio/SrtpMedia.cpp" $srtp_flags $(pkg-config --cflags --libs Qt6Network) -o "$temp/session"
  PATH="$temp/bin:$PATH" "$temp/session" "$temp/pem"
fi
if [ "${1:-}" = "--pipewire" ]; then
  python3 -B "$here/pipewire_audio_tls.py" "$temp/test" "$temp/pem"
fi
