What does Windows say about a TLS server whose certificate is wrong in one way or another?

run.cmd (from an administrator's command prompt, up to 10 minutes) does everything:
  1. puts the issuer in root.cer into the machine's store of trusted issuers,
  2. runs tr64.exe and tr32.exe,
  3. takes the issuer out again and says whether it is gone.
When it is stopped before its end, run remove.cmd (as administrator).

The programs talk only to themselves, on 127.0.0.1 (ports 9700-9715, 9750-9765, 9780, 9781). They put the keys
of the test servers into the key store of the user and delete them at the end. The certificates are good for less
than 60 days, and the private keys of the issuers were thrown away.

Results: results\tr64.txt and results\tr32.txt (please send both, and results\version.txt).

Servers:
  good       nothing wrong
  revoked    in the list of revoked certificates
  date       expired
  daterev    expired and revoked
  nolist     names no list
  silent     the server of its list never answers
  gone       the server of its list says 404
  closed     nobody listens where its list should be
  usage      only for clients
  usagedate  only for clients, and expired
  usagerev   only for clients, and revoked
  damaged    the signature is wrong
Flags of the credentials: 100/200/400 check the end/chain/chain without root, 800 ignore a missing list,
1000 ignore a list that cannot be reached. LDAP: with SSL and with StartTLS, with and without a callback for the
certificate of the server.
lists.cmd (the same way, 5 minutes) asks one more question: what if no list of the issuer can be had at all? In
run.cmd the servers "silent", "gone" and "closed" share their issuer with "good", whose list was read before, and
Windows takes that one for them too. Here they are "gone2", "closed2" and "silent3", and their issuer is root2.cer.
Results: results\lists64.txt and results\lists32.txt.

Source: tr.c, mkpki.sh (makes the certificates with OpenSSL).
