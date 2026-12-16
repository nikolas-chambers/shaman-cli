#!/bin/sh
# Install shaman: curl -fsSL https://raw.githubusercontent.com/nikolas-chambers/shaman-cli/main/scripts/install.sh | sh
#
# Picks the release binary for this machine (Linux x64/arm64, macOS arm64/x64, Android Termux) and puts it in
# ~/.local/bin (Termux: $PREFIX/bin). Options via environment:
#   SHAMAN_VERSION=v0.2.0      a specific release (default: latest)
#   SHAMAN_INSTALL_DIR=/usr/local/bin
#   SHAMAN_ALLOW_UNVERIFIED=1  install even if SHA256SUMS has no entry for the asset (not recommended)
set -eu

repo="${SHAMAN_REPO:-nikolas-chambers/shaman-cli}"
base="${SHAMAN_INSTALL_BASE:-https://github.com/$repo/releases}"  # test hook
version="${SHAMAN_VERSION:-latest}"

os="$(uname -s)"; arch="$(uname -m)"
case "$arch" in x86_64|amd64) arch=x64 ;; aarch64|arm64) arch=arm64 ;; *) echo "unsupported CPU: $arch" >&2; exit 1 ;; esac
if [ -n "${PREFIX:-}" ] && case "$PREFIX" in *com.termux*) true ;; *) false ;; esac; then
  asset="shaman-android-termux-aarch64"; dir="${SHAMAN_INSTALL_DIR:-$PREFIX/bin}"
  echo "Termux: installing libcurl and openssl first"; pkg install -y libcurl openssl >/dev/null
else
  case "$os" in
    Linux) asset="shaman-linux-$arch" ;;
    Darwin) asset="shaman-macos-$arch" ;;
    *) echo "unsupported OS: $os (on Windows use install.ps1)" >&2; exit 1 ;;
  esac
  dir="${SHAMAN_INSTALL_DIR:-$HOME/.local/bin}"
fi

if [ "$version" = latest ]; then
  url="$base/latest/download/$asset"; sums_url="$base/latest/download/SHA256SUMS"
else
  url="$base/download/$version/$asset"; sums_url="$base/download/$version/SHA256SUMS"
fi
tmp="$(mktemp)"; sums="$(mktemp)"; trap 'rm -f "$tmp" "$sums"' EXIT
echo "Downloading $asset ($version)..."
if command -v curl >/dev/null; then curl -fsSL "$url" -o "$tmp"; else wget -qO "$tmp" "$url"; fi

expected=""
if command -v curl >/dev/null; then curl -fsSL "$sums_url" -o "$sums" 2>/dev/null && expected="$(awk -v a="$asset" '{n=$2; sub(/^\*/, "", n); if (n == a) print $1}' "$sums")" || expected=""; else wget -qO "$sums" "$sums_url" 2>/dev/null && expected="$(awk -v a="$asset" '{n=$2; sub(/^\*/, "", n); if (n == a) print $1}' "$sums")" || expected=""; fi
if [ -n "$expected" ]; then
  if command -v sha256sum >/dev/null; then actual="$(sha256sum "$tmp" | awk '{print $1}')"
  elif command -v shasum >/dev/null; then actual="$(shasum -a 256 "$tmp" | awk '{print $1}')"
  elif command -v openssl >/dev/null; then actual="$(openssl dgst -sha256 "$tmp" | awk '{print $NF}')"
  else echo "cannot verify checksum: no sha256sum/shasum/openssl found" >&2; exit 1; fi
  if [ "$actual" != "$expected" ]; then
    echo "checksum mismatch for $asset (expected $expected, got $actual)" >&2; exit 1
  fi
  echo "Verified sha256 ${actual%????????????????????????????????????????????????}"
elif [ "${SHAMAN_ALLOW_UNVERIFIED:-}" = "1" ]; then
  echo "warning: no checksum available; continuing unverified because SHAMAN_ALLOW_UNVERIFIED=1" >&2
else
  echo "refusing unverified install: no SHA256SUMS entry for $asset" >&2
  echo "set SHAMAN_ALLOW_UNVERIFIED=1 to override (not recommended)" >&2
  exit 1
fi

mkdir -p "$dir"
chmod 755 "$tmp"
mv "$tmp" "$dir/shaman"
trap - EXIT
echo "Installed $dir/shaman ($("$dir/shaman" --version 2>/dev/null || echo "run it to check"))"
case ":$PATH:" in *":$dir:"*) ;; *) echo "Add $dir to your PATH, e.g.: echo 'export PATH=\"$dir:\$PATH\"' >> ~/.profile" ;; esac
echo "Next: shaman auth login <provider>   (or just run shaman if you use the GitHub CLI)"
