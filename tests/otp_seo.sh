set -u
fail=0; ck(){ if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=$((fail+1)); fi; }
cd "$(dirname "$0")/.." || exit 2
S=${SLIM_BIN:-$PWD/slimium}
T=$(mktemp -d /tmp/rev3.XXXXXX); export SLIM_STATE_DIR=$T/st SLIM_OTP_STORE=$T/otp.json
ck rfc6238 "$S otp selftest >/dev/null"
echo "=== cross-check vs independent python TOTP (now) ==="
SEED=JBSWY3DPEHPK3PXP
mine=$($S otp code --seed $SEED --time 1796900000)
ref=$(python3 -c "
import hmac,hashlib,base64,struct
k=base64.b32decode('$SEED');c=struct.pack('>Q',1796900000//30)
h=hmac.new(k,c,hashlib.sha1).digest();o=h[19]&15
print('%06d'%((struct.unpack('>I',h[o:o+4])[0]&0x7fffffff)%1000000))")
ck cross-check '[ "$mine" = "$ref" ]'
echo "=== store ==="
$S otp add github "otpauth://totp/GitHub:jaime%40example.com?secret=$SEED&issuer=GitHub"
$S otp add 'bad name!' $SEED 2>&1 | head -1
$S otp add x NOT-BASE32-1 2>&1 | head -1
$S otp list
ck perm600 '[ "$(stat -c %a $SLIM_OTP_STORE)" = 600 ]'
ck no-seed-leak '[ "$( { $S --json otp list; $S --json otp code github; } | grep -c $SEED )" = 0 ]'
echo "code by issuer match: $($S otp code GitHub) == $($S otp code --seed $SEED)"
chmod 644 $SLIM_OTP_STORE; $S otp list 2>&1 | head -1; chmod 600 $SLIM_OTP_STORE
$S otp rm github; $S otp list
echo
echo "=== seo robots / crawl ==="
mkdir -p $T/www/blog $T/www/private
printf 'User-agent: *\nDisallow: /private/\nSitemap: http://127.0.0.1:8891/sitemap.xml\n' > $T/www/robots.txt
printf '<html lang=en><title>Home page of the test site</title><meta name=description content="A test site home page description long enough to be a reasonable meta description.">' > $T/www/index.html
printf '<h1>Home</h1><a href=/blog/a.html>a</a> <a href=/blog/b.html>b</a> <a href=/private/x.html>x</a> <a href=https://example.com>ext</a>' >> $T/www/index.html
printf '<title>A</title><h1>A</h1><img src=x.png><a href=/blog/b.html>b</a>' > $T/www/blog/a.html
printf '<title>B post title for the blog</title><h1>B</h1><h1>B2</h1>' > $T/www/blog/b.html
printf '<title>secret</title>' > $T/www/private/x.html
(cd $T/www && exec python3 -m http.server 8891 --bind 127.0.0.1 >/dev/null 2>&1) & H=$!
trap '$S --session sx stop >/dev/null 2>&1; kill $H 2>/dev/null; rm -rf "$T"' EXIT
sleep 0.5
$S --session sx start --port 9561 --user-data-dir $T/udd >/dev/null
$S --session sx seo robots http://127.0.0.1:8891/
$S --session sx seo crawl http://127.0.0.1:8891/ --max-pages 10 --delay-ms 50
crawl_json=$($S --session sx --json seo crawl http://127.0.0.1:8891/ --max-pages 10 --delay-ms 0 2>&1)
urls=$(printf "%s" "$crawl_json" | python3 -c 'import sys,json;print(",".join(sorted(p["url"].split("8891")[1] for p in json.load(sys.stdin)["results"])))')
ck crawl-honours-robots '[ "$urls" = "/,/blog/a.html,/blog/b.html" ]'
ntabs=$(curl -s http://127.0.0.1:9561/json/list | python3 -c 'import sys,json;print(sum(1 for t in json.load(sys.stdin) if t["type"]=="page"))')
ck crawl-tab-closed '[ "$ntabs" = 1 ]'
$S --session sx stop >/dev/null; kill $H 2>/dev/null; rm -rf $T
echo "== otp_seo: $fail failed"; [ $fail = 0 ]
