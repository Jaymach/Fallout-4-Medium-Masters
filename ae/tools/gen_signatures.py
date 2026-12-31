#!/usr/bin/env python3
"""Makes src/signatures.h from a Fallout4.exe 1.11.240: for every place the plugin uses, the code there with all relative
addresses masked out. Checks that each pattern is found exactly once. With a second
executable it also reports where each pattern is in that one.
usage: gen_signatures.py Fallout4_1.11.240.exe [other.exe]        needs: pip install pefile capstone"""
import sys, re, os, pefile, capstone
from capstone import x86
# key, what it is, first byte, end, the address the plugin uses (all RVAs in 1.11.240), core?
S=[
('HeaderFlags','header flags mask',0x2f6217,0x2f6238,0x2f6217,1),
('AdjustFormID','file form ID to load order form ID',0x2f91c0,0x2f9202,0x2f91c0,1),
('RecordHeader','record header form ID',0x2f9b0f,0x2f9b80,0x2f9b15,1),
('AddFile','adding a plugin to the full or light list',0x2e6dc0,0x2e6e2c,0x2e6dc0,1),
('OpenFiles','opening the plugins',0x2e8220,0x2e8263,0x2e8249,1),
('ClearFiles','emptying the plugin lists',0x2e8cc4,0x2e8cfc,0x2e8cc4,1),
('RemoveFile','deleting a plugin',0x2e6ae7,0x2e6b17,0x2e6af1,1),
('SaveList','plugin list written to a save',0xbee192,0xbee1b4,0xbee19b,1),
('SaveList2','plugin list written to a buffer',0xbef538,0xbef559,0xbef541,1),
('StreamList','plugin list written to a form stream',0x4446b3,0x4446ce,0x4446bb,1),
('ThreadClone','page cache of a plugin opened for another thread',0x2f9f91,0x2f9fbe,0x2f9fa8,1),
('GetFileForID','plugin of a form ID',0x2ec910,0x2ec954,0x2ec910,1),
('ConstructGetFile','plugin of a form ID, form tables',0x32be70,0x32bed2,0x32be70,1),
('SaveConvert','saved form ID to current form ID',0xbedf40,0xbedf9c,0xbedf40,1),
('SaveGamePtr','save data being loaded',0xbeacc0,0xbeacd8,0xbeaccc,1),
('ReadForm','plugin of a form ID in a form stream',0x444bcf,0x444c21,0x444bcf,1),
('VoiceFile','plugin of a voice file',0x694ae3,0x694b3e,0x694ae3,1),
('Scol1','static collection mesh name 1',0x43b271,0x43b2a1,0x43b278,1),
('Scol2','static collection mesh name 2',0x43d369,0x43d398,0x43d370,1),
('CellBlock','interior cell block',0x4c400e,0x4c4030,0x4c4011,1),
('CellSubBlock','interior cell sub-block',0x4c409e,0x4c40be,0x4c40a1,1),
('FaceName','FaceGen file name',0x655890,0x6558b2,0x655897,1),
('FaceGeom','FaceGen mesh file name',0x658ece,0x658f01,0x658ed4,0),
('Voice','voice file name',0x693dfd,0x693e20,0x693e00,1),
('FaceTint','FaceGen tint file name',0x6f43b7,0x6f43ed,0x6f43ba,1),
('Holotape1','holotape file name 1',0xad6342,0xad6386,0xad6368,1),
('Holotape2','holotape file name 2',0xad6ce0,0xad6d2a,0xad6d0c,1),
('AnyMods','check whether any mod is loaded',0x2e8fe1,0x2e8ffe,0x2e8fef,0),
('Precombine','plugin of a precombined mesh',0x48bed5,0x48bf30,0x48bee2,0),
('RefrKeys','cell IDs from .cdx files',0x485226,0x48525f,0x48522b,0),
('CdxCalls','index a .cdx file gets',0x2e8190,0x2e81aa,0x2e819e,0),
('CdxCall2','index a .cdx file gets, active plugin',0x2e81d0,0x2e81f1,0x2e81e0,0),
('CdxKey','key of a .cdx entry',0x490a15,0x490a2d,0x490a19,0),
('Previs1','previs file name 1',0x4d5480,0x4d54d9,0x4d54cb,0),
('Previs2','previs file name 2',0x4d5520,0x4d5583,0x4d5575,0),
('Previs3','previs file name 3',0x4d55e0,0x4d5643,0x4d5635,0),
('Previs4','previs file name in cell loading',0x4c7cae,0x4c7ce2,0x4c7cd4,0),
('DoorKey','closed doors with previs',0x21b4380,0x21b439c,0x21b4388,0),
('LabelCheck','form ID against a group\'s label',0x3135b0,0x3135be,0x3135b0,0),
('LandSeek','search for a cell\'s landscape by form',0x4b6f39,0x4b6f5b,0x4b6f44,0),
('LandWorld','search for a cell\'s landscape by place',0x4b6fdb,0x4b7001,0x4b6ff4,0),
('LandAttach','landscape in cells with previs',0x4b8002,0x4b80ad,0x4b8085,0),
('LandSetID1','previs map: landscape gets an ID 1',0x4b2cae,0x4b2cc5,0x4b2cb7,0),
('LandSetID2','previs map: landscape gets an ID 2',0x4b2cce,0x4b2cee,0x4b2ce9,0),
('LandDetach','previs map: landscape detached',0x4b87c6,0x4b87e6,0x4b87da,0),
('RefRegister','previs map: reference registered',0x5091e3,0x5091f9,0x5091f4,0),
('RefStatic','references in a cell\'s own previs',0x509082,0x5090b6,0x509087,0),
('RefSet3D1','previs map: reference mesh 1',0x50c5cb,0x50c5eb,0x50c5e6,0),
('RefSet3D2','previs map: reference mesh 2',0x50d80a,0x50d822,0x50d81d,0),
('WaterAdd','previs map: water added',0x518ae4,0x518afe,0x518af9,0),
('WaterRemove','previs map: water removed',0x518b71,0x518b89,0x518b84,0),
('AutoWater','previs map: generated water',0x7e4af5,0x7e4b10,0x7e4b03,0),
('Deleter','previs map: deleted mesh',0xc24431,0xc2444f,0xc2444a,0),
('ScriptGetFormID','Form.GetFormID, for scripts',0x1144ec0,0x1144edd,0x1144ec0,0),
('ScriptGetForm','Game.GetForm, for scripts',0x1129ec0,0x1129ee5,0x1129ec0,0),
('ExtCell1','exterior cell by name 1',0xc3f1b3,0xc3f1d4,0xc3f1cf,0),
('ExtCell2','exterior cell by name 2',0xd560a7,0xd560c8,0xd560c3,0),
]
def text(path):
    pe=pefile.PE(path,fast_load=True); s=pe.sections[0]
    return s.VirtualAddress,s.get_data()[:s.Misc_VirtualSize]
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_64); md.detail=True
base,t=text(sys.argv[1])
other=text(sys.argv[2]) if len(sys.argv)>2 else None
rows=[];bad=0
for key,what,a,b,site,core in S:
    assert all(any(i.address==x for i in md.disasm(t[a-base:b+16-base],a)) for x in (site,b)),(key,'boundary')
    raw=t[a-base:b-base]; mask=[True]*len(raw)
    for i in md.disasm(raw,a):
        o=i.address-a
        rel=i.group(x86.X86_GRP_JUMP) or i.group(x86.X86_GRP_CALL)
        if rel and i.operands[0].type==x86.X86_OP_IMM and i.size>=5:
            for k in range(i.size-4,i.size): mask[o+k]=False
        for op in i.operands:
            if op.type==x86.X86_OP_MEM and op.mem.base==x86.X86_REG_RIP:
                for k in range(i.disp_offset,i.disp_offset+4): mask[o+k]=False
    # a pattern may end inside an instruction only if every byte was decoded
    assert sum(i.size for i in md.disasm(raw,a))==len(raw),(key,'ends inside an instruction')
    rx=re.compile(b''.join(re.escape(raw[k:k+1]) if mask[k] else b'.' for k in range(len(raw))),re.S)
    hits=[m.start()+base for m in rx.finditer(t)]
    line='%-18s %8x  %d match(es)'%(key,site,len(hits))
    if hits!=[a]: line+='  NOT UNIQUE '+str([hex(h) for h in hits]); bad=1
    if other:
        h2=[m.start()+other[0]+site-a for m in rx.finditer(other[1])]
        line+='   other: '+(' '.join('%x'%h for h in h2) or 'NONE')
        if len(h2)!=1: bad=1
    print(line)
    rows.append('    {"%s", "%s", "%s", 0x%x, %d, 0x%x},'%(key,what,''.join('%02x'%raw[k] if mask[k] else '??' for k in range(len(raw))),site-a,core,site))
out=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','src','signatures.h')
with open(out,'w') as f:
    f.write('// Made by tools/gen_signatures.py from Fallout4.exe 1.11.240. ?? is a relative address, which differs between versions.\n')
    f.write('// name, what it is, code, offset of the place the plugin uses, core (1) or optional (0), its address in 1.11.240\n')
    f.write('enum SigId {\n'+''.join('    k%s,\n'%s[0] for s in S)+'    kSigCount\n};\n')
    f.write('static const Signature kSignatures[kSigCount] = {\n'+'\n'.join(rows)+'\n};\n')
sys.exit(bad)
