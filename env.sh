# source this from the project folder: the portable tools build.ps1 put in tools/
_r="$(cd "$(dirname "${BASH_SOURCE[0]}")"; pwd)"
export PATH="$_r/tools/python:$_r/tools/cmake/bin:$_r/tools/ninja:$_r/tools/llvm-mingw/bin:$PATH"
export CC=clang CXX=clang++
