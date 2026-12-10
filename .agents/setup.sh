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
  libxkbcommon-x11-0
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

if [ ! -f "${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" ] || [ ! -x "${QT_DIR}/bin/qmllint" ]; then
  mkdir -p "${QT_INSTALL_ROOT}"
  (
    cd "${TMPDIR:-/tmp}"
    if command -v uvx >/dev/null 2>&1; then
      uvx --from aqtinstall aqt install-qt -O "${QT_INSTALL_ROOT}" linux desktop "${QT_VERSION}" linux_gcc_64
    else
      python3 -m pip install --user --quiet aqtinstall
      python3 -m aqt install-qt -O "${QT_INSTALL_ROOT}" linux desktop "${QT_VERSION}" linux_gcc_64
    fi
  )
fi

if [ ! -f "${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" ]; then
  echo "Error: Qt6Config.cmake not found at ${QT_DIR}/lib/cmake/Qt6/Qt6Config.cmake" >&2
  exit 1
fi
if [ ! -x "${QT_DIR}/bin/qmllint" ]; then
  echo "Error: qmllint not found at ${QT_DIR}/bin/qmllint" >&2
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
