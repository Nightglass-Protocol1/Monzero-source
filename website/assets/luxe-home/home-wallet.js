// Landing page wallet block: mention the inviter when the visitor came through a referral link.
(function () {
  "use strict";
  const m = document.cookie.match(/(?:^|; )mz_ref=([A-Za-z0-9]{8})(?:;|$)/);
  let code = m ? m[1] : new URLSearchParams(location.search).get("ref") || "";
  if (!/^[A-Za-z0-9]{8}$/.test(code)) return;
  const box = document.getElementById("wallet-invite"), out = document.getElementById("wallet-invite-code");
  if (!box || !out) return;
  out.textContent = code;
  box.hidden = false;
})();
