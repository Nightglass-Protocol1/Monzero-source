// Wallet and download pages: Build-with-AI dialogs, and old /download/#section links.
(function () {
  "use strict";
  document.querySelectorAll("[data-open-dialog]").forEach((button) => {
    const dialog = document.getElementById(button.dataset.openDialog);
    if (!dialog || typeof dialog.showModal !== "function") return;
    button.addEventListener("click", () => {
      dialog.showModal();
      const area = dialog.querySelector("textarea");
      if (area) { area.scrollTop = 0; }
    });
    dialog.addEventListener("click", (event) => { if (event.target === dialog) dialog.close(); });
  });
  // Selecting the whole prompt with one click helps where the clipboard is blocked.
  document.querySelectorAll(".dl-prompt").forEach((area) => area.addEventListener("focus", () => area.select()));

  // The downloads used to be one long page; keep its old anchors working.
  if (location.pathname === "/download/" && location.hash) {
    const moved = {
      "#download": "/download/linux/", "#packages": "/download/source/", "#web-wallet": "/wallet/",
      "#android": "/download/android/#android", "#android-beta": "/download/android/#android-beta",
      "#windows": "/download/windows/", "#box": "/download/box/", "#macos": "/download/macos/",
    }[location.hash];
    if (moved) location.replace(moved);
  }
})();
