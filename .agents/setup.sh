#!/usr/bin/env bash
set -euo pipefail

if [ "$(uname -s)" != "Linux" ]; then
  echo "Error: .agents/setup.sh only supports Linux (found $(uname -s))." >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

QT_VERSION="${QT_VERSION:-6.12.0}"
QT_INSTALL_ROOT="${QT_INSTALL_ROOT:-${HOME}/Qt}"
QT_DIR="${QT_INSTALL_ROOT}/${QT_VERSION}/gcc_64"
BR_VERSION="${BR_VERSION:-0.7.6}"
BV_VERSION="${BV_VERSION:-0.29.1}"

APT_PACKAGES=(
  ninja-build
  protobuf-compiler
  libprotobuf-dev
  libgl1-mesa-dev
  libgl1-mesa-dri
  libglx-mesa0
  libegl1-mesa-dev
  libxcb-glx0
  libxcb-cursor0
  libxcb-icccm4
  libxcb-image0
  libxcb-keysyms1
  libxcb-render-util0
  libxcb-shape0
  libxcb-xinerama0
  libxcb-xkb1
  libxkbcommon-dev
  libxkbcommon-x11-0
  libvulkan-dev
  libvulkan1
  mesa-vulkan-drivers
  xvfb
  clang-format
)

MISSING_APT=()
for pkg in "${APT_PACKAGES[@]}"; do
  status="$(dpkg-query -W -f='${Status}' "${pkg}" 2>/dev/null || true)"
  if [ "${status}" != "install ok installed" ]; then
    MISSING_APT+=("${pkg}")
  fi
done

run_apt() {
  if [ "$(id -u)" -ne 0 ]; then
    sudo DEBIAN_FRONTEND=noninteractive apt-get "$@"
  else
    DEBIAN_FRONTEND=noninteractive apt-get "$@"
  fi
}

if [ "${#MISSING_APT[@]}" -gt 0 ]; then
  run_apt update -qq
  run_apt install -y "${MISSING_APT[@]}"
fi

if ! command -v cmake-format >/dev/null 2>&1 && [ ! -x "${HOME}/.local/bin/cmake-format" ]; then
  if command -v uv >/dev/null 2>&1; then
    uv tool install --quiet 'cmakelang[yaml]'
  else
    python3 -m pip install --user --quiet 'cmakelang[yaml]'
  fi
fi

export PATH="${HOME}/.local/bin:${PATH}"

CMAKE_MIN_MAJOR="${CMAKE_MIN_MAJOR:-4}"
current_cmake_major() {
  if command -v cmake >/dev/null 2>&1; then
    cmake --version | awk 'NR==1 { split($3, v, "."); print v[1] + 0 }'
  else
    echo 0
  fi
}

if [ "$(current_cmake_major)" -lt "${CMAKE_MIN_MAJOR}" ]; then
  if command -v uv >/dev/null 2>&1; then
    uv tool install --quiet cmake
  else
    python3 -m pip install --user --quiet cmake
  fi
fi

if [ "$(current_cmake_major)" -lt "${CMAKE_MIN_MAJOR}" ]; then
  echo "Error: cmake >= ${CMAKE_MIN_MAJOR}.0 not found on PATH" >&2
  exit 1
fi

if [ ! -f "${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" ] \
  || [ ! -f "${QT_DIR}/lib/cmake/Qt6ShaderTools/Qt6ShaderToolsConfig.cmake" ] \
  || [ ! -f "${QT_DIR}/lib/cmake/Qt6TaskTree/Qt6TaskTreeConfig.cmake" ] \
  || [ ! -x "${QT_DIR}/bin/qmllint" ]; then
  mkdir -p "${QT_INSTALL_ROOT}"
  (
    cd "${TMPDIR:-/tmp}"
    if command -v uvx >/dev/null 2>&1; then
      uvx --from aqtinstall aqt install-qt -O "${QT_INSTALL_ROOT}" linux desktop "${QT_VERSION}" linux_gcc_64 -m qtshadertools qttasktree
    else
      python3 -m pip install --user --quiet aqtinstall
      python3 -m aqt install-qt -O "${QT_INSTALL_ROOT}" linux desktop "${QT_VERSION}" linux_gcc_64 -m qtshadertools qttasktree
    fi
  )
fi

if [ ! -f "${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" ]; then
  echo "Error: Qt6Config.cmake not found at ${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" >&2
  exit 1
fi
if [ ! -f "${QT_DIR}/lib/cmake/Qt6ShaderTools/Qt6ShaderToolsConfig.cmake" ]; then
  echo "Error: Qt6ShaderToolsConfig.cmake not found at ${QT_DIR}/lib/cmake/Qt6ShaderTools/Qt6ShaderToolsConfig.cmake" >&2
  exit 1
fi
if [ ! -f "${QT_DIR}/lib/cmake/Qt6TaskTree/Qt6TaskTreeConfig.cmake" ]; then
  echo "Error: Qt6TaskTreeConfig.cmake not found at ${QT_DIR}/lib/cmake/Qt6TaskTree/Qt6TaskTreeConfig.cmake" >&2
  exit 1
fi
if [ ! -x "${QT_DIR}/bin/qmllint" ]; then
  echo "Error: qmllint not found at ${QT_DIR}/bin/qmllint" >&2
  exit 1
fi

if ! command -v br >/dev/null 2>&1 && [ ! -x "${HOME}/.local/bin/br" ]; then
  case "$(uname -m)" in
    x86_64|amd64) BR_ARCH="amd64" ;;
    aarch64|arm64) BR_ARCH="arm64" ;;
    *)
      echo "Error: unsupported architecture for beads_rust: $(uname -m)" >&2
      exit 1
      ;;
  esac

  BR_ARCHIVE="br-${BR_VERSION}-linux_${BR_ARCH}.tar.gz"
  BR_BASE_URL="https://github.com/Dicklesworthstone/beads_rust/releases/download/v${BR_VERSION}"
  (
    BR_TMPDIR="$(mktemp -d)"
    trap 'rm -rf "${BR_TMPDIR}"' EXIT
    cd "${BR_TMPDIR}"
    curl -fsSL -o "${BR_ARCHIVE}" "${BR_BASE_URL}/${BR_ARCHIVE}"
    curl -fsSL -o "${BR_ARCHIVE}.sha256" "${BR_BASE_URL}/${BR_ARCHIVE}.sha256"
    sha256sum -c "${BR_ARCHIVE}.sha256"
    tar -xzf "${BR_ARCHIVE}" br
    mkdir -p "${HOME}/.local/bin"
    install -m 0755 br "${HOME}/.local/bin/br"
  )
fi

if ! command -v br >/dev/null 2>&1 && [ ! -x "${HOME}/.local/bin/br" ]; then
  echo "Error: br binary not found after beads_rust installation" >&2
  exit 1
fi

if ! command -v bv >/dev/null 2>&1 && [ ! -x "${HOME}/.local/bin/bv" ]; then
  case "$(uname -m)" in
    x86_64|amd64) BV_ARCH="amd64" ;;
    aarch64|arm64) BV_ARCH="arm64" ;;
    *)
      echo "Error: unsupported architecture for beads_viewer: $(uname -m)" >&2
      exit 1
      ;;
  esac

  BV_ARCHIVE="bv_${BV_VERSION}_linux_${BV_ARCH}.tar.gz"
  BV_BASE_URL="https://github.com/Dicklesworthstone/beads_viewer/releases/download/v${BV_VERSION}"
  (
    BV_TMPDIR="$(mktemp -d)"
    trap 'rm -rf "${BV_TMPDIR}"' EXIT
    cd "${BV_TMPDIR}"
    curl -fsSL -o "${BV_ARCHIVE}" "${BV_BASE_URL}/${BV_ARCHIVE}"
    curl -fsSL -o "${BV_ARCHIVE}.sha256" "${BV_BASE_URL}/${BV_ARCHIVE}.sha256"
    sha256sum -c "${BV_ARCHIVE}.sha256"
    tar -xzf "${BV_ARCHIVE}" bv
    mkdir -p "${HOME}/.local/bin"
    install -m 0755 bv "${HOME}/.local/bin/bv"
  )
fi

if ! command -v bv >/dev/null 2>&1 && [ ! -x "${HOME}/.local/bin/bv" ]; then
  echo "Error: bv binary not found after beads_viewer installation" >&2
  exit 1
fi

BASHRC="${HOME}/.bashrc"
touch "${BASHRC}"
sed -i '/case \$- in/,/esac/d' "${BASHRC}" 2>/dev/null || true

append_bashrc_line() {
  local line="$1"
  grep -qxF "${line}" "${BASHRC}" || printf '%s\n' "${line}" >> "${BASHRC}"
}

append_bashrc_line "export QT_DIR=\"${QT_DIR}\""
append_bashrc_line "case \":\${CMAKE_PREFIX_PATH:-}:\" in *\":${QT_DIR}:\"*) ;; *) export CMAKE_PREFIX_PATH=\"${QT_DIR}\${CMAKE_PREFIX_PATH:+:\${CMAKE_PREFIX_PATH}}\" ;; esac"
append_bashrc_line "case \":\${PATH}:\" in *\":${QT_DIR}/bin:\"*) ;; *) export PATH=\"${QT_DIR}/bin:\${PATH}\" ;; esac"
append_bashrc_line "case \":\${PATH}:\" in *\":\${HOME}/.local/bin:\"*) ;; *) export PATH=\"\${HOME}/.local/bin:\${PATH}\" ;; esac"

if [ ! -f "${REPO_ROOT}/.envrc" ]; then
  cat > "${REPO_ROOT}/.envrc" <<EOF
export QT_DIR="${QT_DIR}"
if [ -n "\$QT_DIR" ]; then
  export CMAKE_PREFIX_PATH="\${QT_DIR}\${CMAKE_PREFIX_PATH:+:\${CMAKE_PREFIX_PATH}}"
  export PATH="\${QT_DIR}/bin:\$PATH"
fi
EOF
fi

if git -C "${REPO_ROOT}" rev-parse --git-dir >/dev/null 2>&1; then
  git -C "${REPO_ROOT}" config core.hooksPath .githooks
fi
