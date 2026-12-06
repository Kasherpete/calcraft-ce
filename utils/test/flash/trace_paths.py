# Bytes executed per path through projectRecords: disassemble with
#   z80-none-elf-objdump -dr -M ez80,adl obj/src/project.S.o > p2.dis   (edit the path below)
# and call run(start, policy, stop) with a policy of branch address -> 'T'/'N'/'F' (F: fall through an
# unconditional jp the program patches to ld bc,nn). Addresses change with every edit of project.S.
import re, sys
D = {}
order = []
for line in open('/tmp/claude-1000/s/372310849086/scratchpad/lst/p2.dis'):
    m = re.match(r'\s*([0-9a-f]+):\t([0-9a-f ]+?)\s*\t(.*)$', line)
    if not m: continue
    a = int(m.group(1), 16); b = len(m.group(2).split()); t = m.group(3).strip()
    D[a] = (b, t); order.append(a)
def target(t):
    m = re.search(r'0x([0-9a-f]+)\s*$', t)
    return int(m.group(1), 16) if m else None
def run(start, policy, stop=(), maxn=4000, verbose=True):
    pc = start; nbytes = 0; n = 0; taken = 0; log = []; stack = []; first = True
    nxt = {a: (order[i+1] if i+1 < len(order) else None) for i, a in enumerate(order)}
    while True:
        b, t = D[pc]; nbytes += b; n += 1
        op = t.split()[0]
        if pc in stop and not first: log.append(f'{pc:x} STOP'); nbytes -= b; n -= 1; break
        first = False
        isb = op in ('jp', 'jr', 'djnz', 'call', 'ret')
        if isb:
            args = t.split(None, 1)[1] if ' ' in t else ''
            cond = op in ('jp', 'jr') and ',' in args and not args.startswith('(')
            if op == 'ret' and not t.startswith('ret ') : pass
            if op == 'ret':
                log.append(f'{pc:x} {t}')
                if stack: pc = stack.pop(); continue
                break
            tg = target(t)
            if '(' in args.split(',')[-1] and op == 'jp':
                log.append(f'{pc:x} {t} INDIRECT'); break
            if op == 'call':
                log.append(f'{pc:x} {t}'); stack.append(nxt[pc]); taken += 1; pc = tg; continue
            if cond or op == 'djnz':
                d = policy.get(pc, 'N'); log.append(f'{pc:x} {t} -> {d}')
                if d == 'T': taken += 1; pc = tg
                else: pc = nxt[pc]
                continue
            else:
                if policy.get(pc) == 'F': log.append(f'{pc:x} {t} -> F'); pc = nxt[pc]; continue
                taken += 1; log.append(f'{pc:x} {t}'); pc = tg; continue
        pc = nxt[pc]
        if n > maxn: log.append('MAXN'); break
    if verbose:
        print('\n'.join(log))
    return nbytes, n, taken
if __name__ == '__main__':
    pass
