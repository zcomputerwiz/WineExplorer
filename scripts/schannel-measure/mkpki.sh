# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# mkpki.sh DIR (use an empty one): a test issuer, its certificates and its list of revoked ones
set -e; mkdir -p $1; cd $1; rm -f *.pfx *.crl *.cer index* serial*; touch index; echo 1000 > serial; echo 1000 > crlnumber
openssl req -x509 -newkey rsa:2048 -nodes -keyout root.key -out root.pem -subj "/CN=wex measuring issuer" -days 60 -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null; openssl x509 -in root.pem -outform DER -out root.cer
printf '[ca]\ndefault_ca=d\n[d]\ndatabase=index\nserial=serial\ncrlnumber=crlnumber\nnew_certs_dir=.\ncertificate=root.pem\nprivate_key=root.key\ndefault_md=sha256\npolicy=p\ndefault_crl_days=59\nunique_subject=no\nx509_extensions=e\n[p]\ncommonName=supplied\n[e]\n' > ca.cnf
i() { # NAME USAGE LIST START END
 { echo "subjectAltName=DNS:localhost,IP:127.0.0.1"; echo "extendedKeyUsage=$2"; [ -n "$3" ] && echo "crlDistributionPoints=URI:$3"; true; } > $1.ext; openssl req -newkey rsa:2048 -nodes -keyout $1.key -out $1.csr -subj "/CN=localhost" 2>/dev/null
 openssl ca -batch -notext -config ca.cnf -extfile $1.ext -startdate $4 -enddate $5 -in $1.csr -out $1.pem 2>/dev/null; }
A=20250101000000Z; Z=$(date -u -d "+58 days" +%Y%m%d000000Z); X=20260101000000Z; L=http://127.0.0.1:9780/list.crl
i good serverAuth $L $A $Z; i revoked serverAuth $L $A $Z; i date serverAuth $L $A $X; i daterev serverAuth $L $A $X; i nolist serverAuth "" $A $Z; i silent serverAuth http://127.0.0.1:9781/a.crl $A $Z; i silent2 serverAuth http://127.0.0.1:9781/b.crl $A $Z
i gone serverAuth http://127.0.0.1:9780/gone.crl $A $Z; i closed serverAuth http://127.0.0.1:9782/a.crl $A $Z; i usage clientAuth $L $A $Z; i usagedate clientAuth $L $A $X; i usagerev clientAuth $L $A $Z; i damaged serverAuth $L $A $Z
openssl x509 -in damaged.pem -outform DER -out d.der; python3 - <<'PY'
b=bytearray(open('d.der','rb').read()); b[-20]^=0x55; open('d.der','wb').write(b)
PY
openssl x509 -inform DER -in d.der -out damaged.pem
for r in revoked daterev usagerev; do openssl ca -batch -config ca.cnf -revoke $r.pem 2>/dev/null; done; openssl ca -batch -config ca.cnf -gencrl -out list.pem 2>/dev/null; openssl crl -in list.pem -outform DER -out list.crl
for n in good revoked date daterev nolist silent silent2 gone closed usage usagedate usagerev damaged; do openssl pkcs12 -export -legacy -in $n.pem -inkey $n.key -out $n.pfx -passout pass:x -certpbe PBE-SHA1-3DES -keypbe PBE-SHA1-3DES -macalg sha1; done; ls *.pfx | wc -l
# a second issuer, whose list nobody can read
openssl req -x509 -newkey rsa:2048 -nodes -keyout root2.key -out root2.pem -subj "/CN=wex measuring issuer 2" -days 60 -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null; openssl x509 -in root2.pem -outform DER -out root2.cer
sed -i 's/=root\.pem/=root2.pem/;s/=root\.key/=root2.key/' ca.cnf
i gone2 serverAuth http://127.0.0.1:9780/gone2.crl $A $Z; i closed2 serverAuth http://127.0.0.1:9782/a2.crl $A $Z; i silent3 serverAuth http://127.0.0.1:9781/c.crl $A $Z
for n in gone2 closed2 silent3; do openssl verify -CAfile root2.pem $n.pem; openssl pkcs12 -export -legacy -in $n.pem -inkey $n.key -out $n.pfx -passout pass:x -certpbe PBE-SHA1-3DES -keypbe PBE-SHA1-3DES -macalg sha1; done
