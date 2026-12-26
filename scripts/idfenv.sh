#!/usr/bin/env sh
# Puts an installer-registered ESP-IDF on this shell's environment. Source it, from the repository root:
#
#     . scripts/idfenv.sh
#
# Returns non-zero, with the environment untouched, when no ESP-IDF could be activated.
# Also usable as a CLion toolchain "environment file", so every CMake profile sees ESP-IDF.
# The environment comes from scripts/utils/idfenv.py --dump (KEY=VALUE lines).

# The sourced file's own path: bash and zsh say; plain sh runs it from the repository root.
if [ -n "${BASH_SOURCE:-}" ]; then
  _idfenv_src=$BASH_SOURCE
elif [ -n "${ZSH_VERSION:-}" ]; then
  eval '_idfenv_src=${(%):-%x}'
else
  _idfenv_src=scripts/idfenv.sh
fi
_idfenv_dir=$(CDPATH= cd -- "$(dirname -- "$_idfenv_src")" && pwd)

if ! _idfenv_dump=$(python3 "$_idfenv_dir/utils/idfenv.py" --dump 2>/dev/null || python "$_idfenv_dir/utils/idfenv.py" --dump); then
  echo 'idfenv: no ESP-IDF install found - run the ESP-IDF export script instead' >&2
  unset _idfenv_src _idfenv_dir _idfenv_dump
  return 1
fi

# Read line by line rather than word-split: zsh does not split an unquoted variable, and the others expand globs in it.
while IFS= read -r _idfenv_line; do
  case $_idfenv_line in
    PYTHON=*) ;;
    *=*) export "${_idfenv_line?}" ;;
  esac
done <<_IDFENV_EOF
$_idfenv_dump
_IDFENV_EOF
unset _idfenv_src _idfenv_dir _idfenv_dump _idfenv_line
