#!/bin/sh
# Runs the FO4Edit script on plugins built in memory, with Free Pascal and a stand-in for the xEdit functions it uses
# (xeditapi.pas here). Usage: sh tools/scripttest/run.sh
set -e
here="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cp "$here/xeditapi.pas" "$here/runtest.pas" "$work/"
mkdir "$work/Edit Scripts" "$work/Data"
SCRIPT="$here/../MediumMasters - Set Medium Flag.pas" OUT="$work/scriptcheck.pas" python3 - <<'PY'
import os
s = open(os.environ['SCRIPT'], encoding='utf-8').read().replace('\r', '')
head = '''{$mode delphi}
unit scriptcheck;
interface
uses SysUtils, Classes, Variants, xeditapi;
var Plugin: IInterface;
function Initialize: integer;
function Process(e: IInterface): integer;
function Finalize: integer;
implementation
'''
assert s.count('unit MediumMastersSetMediumFlag;') == 1 and s.count('\tPlugin: IInterface;\n') == 1
s = s.replace('unit MediumMastersSetMediumFlag;', head).replace('\tPlugin: IInterface;\n', '')
# xEdit's separator; the only change to the script's own code, for running on Linux
s = s.replace("'Edit Scripts\\'", "'Edit Scripts/'")
open(os.environ['OUT'], 'w').write(s)
PY
cd "$work"
fpc -Mdelphi -O2 runtest.pas > build.txt 2>&1 || { cat build.txt; exit 1; }
./runtest "$work"
