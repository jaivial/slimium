#!/usr/bin/env bash
# QR decoder vs python-qrcode: versions 1-25 x L/M/Q/H, several scales, numeric/alnum, Reed-Solomon repairs.
set -u
cd "$(dirname "$0")/.." || exit 2
python3 -c 'import qrcode' 2>/dev/null || { echo "skip: python qrcode missing"; exit 0; }
B=$(mktemp /tmp/qrt.XXXXXX); trap 'rm -f $B' EXIT
${CC:-gcc} -std=c11 -O2 -Wall -Wextra -Werror -Isrc -o $B tests/unit/qr_decode_main.c src/qr.c || exit 1
python3 - "$B" <<'EOF'
import qrcode, random, subprocess, sys
random.seed(7)
LV={'L':qrcode.constants.ERROR_CORRECT_L,'M':qrcode.constants.ERROR_CORRECT_M,'Q':qrcode.constants.ERROR_CORRECT_Q,'H':qrcode.constants.ERROR_CORRECT_H}
cases=[]
def add(text, ver, lv, scale, noise, mode=None):
    q=qrcode.QRCode(version=ver, error_correction=LV[lv], border=4, box_size=1)
    q.add_data(text if mode is None else qrcode.util.QRData(text, mode=mode)); q.make(fit=ver is None)
    m=[row[:] for row in q.get_matrix()]; n=len(m); border=4; N=n-2*border; k=0
    while k<noise:
        r,c=random.randrange(border,n-border),random.randrange(border,n-border); rr,cc=r-border,c-border
        if (rr<9 and cc<9) or (rr<9 and cc>=N-8) or (rr>=N-8 and cc<9) or rr==6 or cc==6: continue
        m[r][c]=not m[r][c]; k+=1
    px=[[1 if m[r//scale][c//scale] else 0 for c in range(n*scale)] for r in range(n*scale)]
    cases.append((text, n*scale, px))
uri="otpauth://totp/Acme%20Corp:ada.lovelace%40example.com?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Acme%20Corp&digits=6&period=30"
for ver in range(1,26):
    for lv in 'LMQH':
        add(''.join(random.choice('abcdefghijklmnopqrstuvwxyz0123456789:/?=&%') for _ in range(5)), ver, lv, random.choice([2,3,4,5]), 0)
for lv in 'LMQH': add(uri, None, lv, 4, 0)
for lv in 'LMQH': add(uri, None, lv, 3, {'L':3,'M':6,'Q':10,'H':14}[lv])
add("12345678901234", 2, 'M', 3, 0, qrcode.util.MODE_NUMBER)
add("HELLO WORLD 42", 2, 'M', 3, 0, qrcode.util.MODE_ALPHA_NUM)
inp=''.join(f"{w} {w}\n"+'\n'.join(''.join(map(str,row)) for row in px)+"\n" for (_,w,px) in cases)
out=subprocess.run([sys.argv[1]],input=inp.encode(),capture_output=True).stdout.decode().splitlines()
bad=sum(1 for (t,_,_),o in zip(cases,out) if o!=t) + max(0, len(cases)-len(out))
print(f"== qr: {len(cases)-bad}/{len(cases)} decoded exactly"); sys.exit(1 if bad else 0)
EOF
