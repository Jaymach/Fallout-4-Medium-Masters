#!/bin/sh
# Syntax-checks the FO4Edit script with Free Pascal against stub declarations of the xEdit script API (xeditapi.pas).
# It only checks that the script compiles; it does not run it. Usage: sh tools/fpcheck/check.sh
set -e
cd "$(dirname "$0")"
python3 - <<'PY'
s = open('../MediumMasters - Set Medium Flag.pas', encoding='utf-8', errors='replace').read().replace('\r', '')
s = s.replace('unit MediumMastersSetMediumFlag;', '''{$mode delphi}
unit scriptcheck;
interface
uses SysUtils, Classes, Variants, xeditapi;
function Initialize: integer;
function Process(e: IInterface): integer;
function Finalize: integer;
implementation
''', 1)
open('scriptcheck.pas', 'w').write(s)
PY
trap 'rm -f scriptcheck.pas scriptcheck.o scriptcheck.ppu xeditapi.o xeditapi.ppu' EXIT
fpc -Mdelphi scriptcheck.pas
