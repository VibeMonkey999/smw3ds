# Minimal SPC700 disassembler: spcdis.py FILE.bin [BASE=0x400] [START] [END]
import sys
T = {}
def op(o, n, fmt): T[o] = (n, fmt)
# fmt placeholders: d=dp byte, a=abs word, i=imm, r=rel, b=bit-dp (d.bit), m=mem.bit (13-bit abs + 3 bit)
tbl = """
00 1 nop
01 1 tcall 0
02 2 set1 $d.0
03 3 bbs $d.0,r
04 2 or a,$d
05 3 or a,!a
06 1 or a,(x)
07 2 or a,[$d+x]
08 2 or a,#i
09 3 or $D,$d
0a 3 or1 c,m
0b 2 asl $d
0c 3 asl !a
0d 1 push psw
0e 3 tset1 !a
0f 1 brk
10 2 bpl r
11 1 tcall 1
12 2 clr1 $d.0
13 3 bbc $d.0,r
14 2 or a,$d+x
15 3 or a,!a+x
16 3 or a,!a+y
17 2 or a,[$d]+y
18 3 or $d2,#i1
19 1 or (x),(y)
1a 2 decw $d
1b 2 asl $d+x
1c 1 asl a
1d 1 dec x
1e 3 cmp x,!a
1f 3 jmp [!a+x]
20 1 clrp
21 1 tcall 2
22 2 set1 $d.1
23 3 bbs $d.1,r
24 2 and a,$d
25 3 and a,!a
26 1 and a,(x)
27 2 and a,[$d+x]
28 2 and a,#i
29 3 and $D,$d
2a 3 or1 c,/m
2b 2 rol $d
2c 3 rol !a
2d 1 push a
2e 3 cbne $d,r
2f 2 bra r
30 2 bmi r
31 1 tcall 3
32 2 clr1 $d.1
33 3 bbc $d.1,r
34 2 and a,$d+x
35 3 and a,!a+x
36 3 and a,!a+y
37 2 and a,[$d]+y
38 3 and $d2,#i1
39 1 and (x),(y)
3a 2 incw $d
3b 2 rol $d+x
3c 1 rol a
3d 1 inc x
3e 2 cmp x,$d
3f 3 call !a
40 1 setp
41 1 tcall 4
42 2 set1 $d.2
43 3 bbs $d.2,r
44 2 eor a,$d
45 3 eor a,!a
46 1 eor a,(x)
47 2 eor a,[$d+x]
48 2 eor a,#i
49 3 eor $D,$d
4a 3 and1 c,m
4b 2 lsr $d
4c 3 lsr !a
4d 1 push x
4e 3 tclr1 !a
4f 2 pcall $d
50 2 bvc r
51 1 tcall 5
52 2 clr1 $d.2
53 3 bbc $d.2,r
54 2 eor a,$d+x
55 3 eor a,!a+x
56 3 eor a,!a+y
57 2 eor a,[$d]+y
58 3 eor $d2,#i1
59 1 eor (x),(y)
5a 2 cmpw ya,$d
5b 2 lsr $d+x
5c 1 lsr a
5d 1 mov x,a
5e 3 cmp y,!a
5f 3 jmp !a
60 1 clrc
61 1 tcall 6
62 2 set1 $d.3
63 3 bbs $d.3,r
64 2 cmp a,$d
65 3 cmp a,!a
66 1 cmp a,(x)
67 2 cmp a,[$d+x]
68 2 cmp a,#i
69 3 cmp $D,$d
6a 3 and1 c,/m
6b 2 ror $d
6c 3 ror !a
6d 1 push y
6e 3 dbnz $d,r
6f 1 ret
70 2 bvs r
71 1 tcall 7
72 2 clr1 $d.3
73 3 bbc $d.3,r
74 2 cmp a,$d+x
75 3 cmp a,!a+x
76 3 cmp a,!a+y
77 2 cmp a,[$d]+y
78 3 cmp $d2,#i1
79 1 cmp (x),(y)
7a 2 addw ya,$d
7b 2 ror $d+x
7c 1 ror a
7d 1 mov a,x
7e 2 cmp y,$d
7f 1 reti
80 1 setc
81 1 tcall 8
82 2 set1 $d.4
83 3 bbs $d.4,r
84 2 adc a,$d
85 3 adc a,!a
86 1 adc a,(x)
87 2 adc a,[$d+x]
88 2 adc a,#i
89 3 adc $D,$d
8a 3 eor1 c,m
8b 2 dec $d
8c 3 dec !a
8d 2 mov y,#i
8e 1 pop psw
8f 3 mov $d2,#i1
90 2 bcc r
91 1 tcall 9
92 2 clr1 $d.4
93 3 bbc $d.4,r
94 2 adc a,$d+x
95 3 adc a,!a+x
96 3 adc a,!a+y
97 2 adc a,[$d]+y
98 3 adc $d2,#i1
99 1 adc (x),(y)
9a 2 subw ya,$d
9b 2 dec $d+x
9c 1 dec a
9d 1 mov x,sp
9e 1 div ya,x
9f 1 xcn a
a0 1 ei
a1 1 tcall 10
a2 2 set1 $d.5
a3 3 bbs $d.5,r
a4 2 sbc a,$d
a5 3 sbc a,!a
a6 1 sbc a,(x)
a7 2 sbc a,[$d+x]
a8 2 sbc a,#i
a9 3 sbc $D,$d
aa 3 mov1 c,m
ab 2 inc $d
ac 3 inc !a
ad 2 cmp y,#i
ae 1 pop a
af 1 mov (x)+,a
b0 2 bcs r
b1 1 tcall 11
b2 2 clr1 $d.5
b3 3 bbc $d.5,r
b4 2 sbc a,$d+x
b5 3 sbc a,!a+x
b6 3 sbc a,!a+y
b7 2 sbc a,[$d]+y
b8 3 sbc $d2,#i1
b9 1 sbc (x),(y)
ba 2 movw ya,$d
bb 2 inc $d+x
bc 1 inc a
bd 1 mov sp,x
be 1 das a
bf 1 mov a,(x)+
c0 1 di
c1 1 tcall 12
c2 2 set1 $d.6
c3 3 bbs $d.6,r
c4 2 mov $d,a
c5 3 mov !a,a
c6 1 mov (x),a
c7 2 mov [$d+x],a
c8 2 cmp x,#i
c9 3 mov !a,x
ca 3 mov1 m,c
cb 2 mov $d,y
cc 3 mov !a,y
cd 2 mov x,#i
ce 1 pop x
cf 1 mul ya
d0 2 bne r
d1 1 tcall 13
d2 2 clr1 $d.6
d3 3 bbc $d.6,r
d4 2 mov $d+x,a
d5 3 mov !a+x,a
d6 3 mov !a+y,a
d7 2 mov [$d]+y,a
d8 2 mov $d,x
d9 2 mov $d+y,x
da 2 movw $d,ya
db 2 mov $d+x,y
dc 1 dec y
dd 1 mov a,y
de 3 cbne $d+x,r
df 1 daa a
e0 1 clrv
e1 1 tcall 14
e2 2 set1 $d.7
e3 3 bbs $d.7,r
e4 2 mov a,$d
e5 3 mov a,!a
e6 1 mov a,(x)
e7 2 mov a,[$d+x]
e8 2 mov a,#i
e9 3 mov x,!a
ea 3 not1 m
eb 2 mov y,$d
ec 3 mov y,!a
ed 1 notc
ee 1 pop y
ef 1 sleep
f0 2 beq r
f1 1 tcall 15
f2 2 clr1 $d.7
f3 3 bbc $d.7,r
f4 2 mov a,$d+x
f5 3 mov a,!a+x
f6 3 mov a,!a+y
f7 2 mov a,[$d]+y
f8 2 mov x,$d
f9 2 mov x,$d+y
fa 3 mov $D,$d
fb 2 mov y,$d+x
fc 1 inc y
fd 1 mov y,a
fe 2 dbnz y,r
ff 1 stop
"""
for line in tbl.strip().split('\n'):
    o, n, f = line.split(' ', 2)
    T[int(o, 16)] = (int(n), f)

def dis1(mem, base, pc):
    o = mem[pc - base]
    n, f = T[o]
    b = mem[pc - base + 1:pc - base + n]
    s = f
    if ' ' in s and (s.endswith(',r') or s.endswith(' r')):
        rel = b[-1]; rel = rel - 256 if rel >= 128 else rel
        s = s.replace(',r', ',$%04x' % (pc + n + rel)).replace(' r', ' $%04x' % (pc + n + rel))
    if '$D,$d' in s:  # dd, ss : operand bytes are src, dst
        s = s.replace('$D,$d', '$%02x,$%02x' % (b[1], b[0]))
    elif '$d2,#i1' in s:
        s = s.replace('$d2,#i1', '$%02x,#$%02x' % (b[1], b[0]))
    else:
        if '!a' in s: s = s.replace('!a', '$%04x' % (b[0] | b[1] << 8))
        mn, _, ops = s.partition(' ')
        if mn in ('or1', 'and1', 'eor1', 'mov1', 'not1') and len(b) == 2:
            w = b[0] | b[1] << 8
            s = mn + ' ' + ops.replace('m', '$%04x.%d' % (w & 0x1fff, w >> 13))
        if '$d' in s: s = s.replace('$d', '$%02x' % b[0], 1)
        if '#i' in s: s = s.replace('#i', '#$%02x' % b[-1])
    return n, s

def main():
    data = open(sys.argv[1], 'rb').read()
    base = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x400
    start = int(sys.argv[3], 16) if len(sys.argv) > 3 else base
    end = int(sys.argv[4], 16) if len(sys.argv) > 4 else base + len(data)
    pc = start
    while pc < end and pc - base < len(data):
        try:
            n, s = dis1(data, base, pc)
        except IndexError:
            break
        print('%04x: %-9s %s' % (pc, data[pc - base:pc - base + n].hex(), s))
        pc += n

if __name__ == '__main__':
    main()
