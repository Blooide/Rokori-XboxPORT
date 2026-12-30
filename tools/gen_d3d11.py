"""Writes empty versions of Direct3D 11's interfaces, for android/direct12.cpp: every function answers "not here" and says so once in the report, so that
only what ANGLE really uses has to be written by hand. Usage: gen_d3d11.py SDK_INCLUDE OUT"""
import re, sys
inc, out = sys.argv[1:3]; text = {f: open(f'{inc}/{f}', encoding='latin1').read() for f in ('um/d3d11.h', 'um/d3d11_1.h', 'shared/dxgi.h')}
def methods(name):
    for t in text.values():
        m = re.search(r'\n\s+(?:MIDL_INTERFACE\("[^"]+"\)|struct [^\n]*)\s*\n\s+' + name + r' : public (\w+)\s*\n\s+\{(.*?)\n\s+\};', t, re.S)
        if m: break
    else: raise SystemExit('no ' + name)
    own = []
    for r, n, a in re.findall(r'virtual\s+(?:/\*.*?\*/\s*)?([\w\s\*]+?)\s+(?:STDMETHODCALLTYPE|__stdcall)\s+(\w+)\s*\((.*?)\)\s*=\s*0;', m[2], re.S): own.append((r.strip(), n, a))
    return (methods(m[1]) if m[1] != 'IUnknown' else []) + own
def args(a):
    a = re.sub(r'/\*.*?\*/', '', a, flags=re.S); a = re.sub(r'\b_[A-Z]\w*_\b(\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\))?', '', a); return ' '.join(a.split())
s = '// Made by tools/gen_d3d11.py.\n'
for n in ('ID3D11Device1', 'ID3D11DeviceContext1', 'IDXGIDevice1'):
    s += f'struct Empty_{n} : {n} {{\n'
    for r, f, a in methods(n):
        body = 'return missing("%s::%s");' % (n, f) if r == 'HRESULT' else 'missing("%s::%s");' % (n, f) + ('' if r == 'void' else ' return {};')
        a = args(a); a = '' if a == 'void' else a; s += f'    {r} STDMETHODCALLTYPE {f}({a}) override {{ {body} }}\n'
    s += '};\n'
open(out, 'w').write(s)
