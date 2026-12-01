/* tio-gui GitHub Pages — Theme Toggle, Tabs, Native <dialog> Lightbox & Live Highlighter */
(function () {
  "use strict";

  var THEME_KEY = "tiogui_color_scheme";
  var metaScheme = document.querySelector('meta[name="color-scheme"]');
  var darkQuery = window.matchMedia("(prefers-color-scheme: dark)");

  /* 1. Two-state color-scheme toggle (system default vs opposite override) */
  function readStoredScheme() {
    try {
      var v = localStorage.getItem(THEME_KEY);
      return v === "light" || v === "dark" ? v : null;
    } catch (e) {
      return null;
    }
  }

  function applyScheme(value) {
    if (!metaScheme) return;
    metaScheme.content = value === "light" || value === "dark" ? value : "light dark";
  }

  var themeBtn = document.getElementById("themeToggle");
  if (themeBtn) {
    themeBtn.addEventListener("click", function () {
      var stored = readStoredScheme();
      var system = darkQuery.matches ? "dark" : "light";
      var rendered = stored || system;
      var target = rendered === "dark" ? "light" : "dark";
      if (target === system) {
        try { localStorage.removeItem(THEME_KEY); } catch (e) {}
        applyScheme(null);
      } else {
        try { localStorage.setItem(THEME_KEY, target); } catch (e) {}
        applyScheme(target);
      }
    });
  }

  window.addEventListener("storage", function (e) {
    if (e.key === THEME_KEY) applyScheme(readStoredScheme());
  });

  /* 2. Native <dialog> light-dismiss fallback for browsers without closedBy (Safari) */
  if (!("closedBy" in HTMLDialogElement.prototype)) {
    var outside = function (e, dialog) {
      var r = dialog.getBoundingClientRect();
      return e.clientX < r.left || e.clientX > r.right || e.clientY < r.top || e.clientY > r.bottom;
    };
    document.querySelectorAll('dialog[closedby="any"]').forEach(function (dialog) {
      var pressedOutside = false;
      dialog.addEventListener("pointerdown", function (e) {
        pressedOutside = outside(e, dialog);
      });
      dialog.addEventListener("pointerup", function (e) {
        if (pressedOutside && outside(e, dialog)) dialog.close();
      });
    });
  }

  /* 3. Mobile navigation drawer (<dialog>) */
  var menuBtn = document.getElementById("menuToggle");
  var navDrawer = document.getElementById("navDrawer");
  if (menuBtn && navDrawer) {
    menuBtn.addEventListener("click", function () {
      if (!navDrawer.open) navDrawer.showModal();
    });
    navDrawer.querySelectorAll("a").forEach(function (link) {
      link.addEventListener("click", function () {
        navDrawer.close();
      });
    });
    navDrawer.addEventListener("close", function () {
      navDrawer.returnValue = "";
    });
  }

  /* 4. Hero mode switcher with WAI-ARIA keyboard navigation */
  var heroTabs = Array.prototype.slice.call(document.querySelectorAll(".hero-tab"));
  var heroCaption = document.getElementById("heroCaption");

  function activateHeroTab(tab, moveFocus) {
    heroTabs.forEach(function (btn) {
      var active = btn === tab;
      btn.setAttribute("aria-selected", active ? "true" : "false");
      btn.tabIndex = active ? 0 : -1;
      var panel = document.getElementById(btn.getAttribute("aria-controls"));
      if (panel) panel.hidden = !active;
      if (active && panel && heroCaption) {
        var trig = panel.querySelector(".media-trigger");
        if (trig) heroCaption.textContent = trig.getAttribute("data-caption") || "";
      }
    });
    if (moveFocus) tab.focus();
  }

  heroTabs.forEach(function (tab, index) {
    tab.addEventListener("click", function () {
      activateHeroTab(tab, false);
    });
    tab.addEventListener("keydown", function (e) {
      var next = index;
      if (e.key === "ArrowRight") next = (index + 1) % heroTabs.length;
      else if (e.key === "ArrowLeft") next = (index - 1 + heroTabs.length) % heroTabs.length;
      else if (e.key === "Home") next = 0;
      else if (e.key === "End") next = heroTabs.length - 1;
      else return;
      e.preventDefault();
      activateHeroTab(heroTabs[next], true);
    });
  });

  /* 5. Native screenshot lightbox (<dialog>) */
  var lightbox = document.getElementById("lightbox");
  var lightboxImg = document.getElementById("lightboxImg");
  var lightboxCaption = document.getElementById("lightboxCaption");

  function visibleImageIn(trigger) {
    var imgs = trigger.querySelectorAll("img");
    for (var i = 0; i < imgs.length; i++) {
      if (getComputedStyle(imgs[i]).display !== "none") return imgs[i];
    }
    return imgs[0] || null;
  }

  if (lightbox && lightboxImg && lightboxCaption) {
    document.querySelectorAll(".media-trigger").forEach(function (trigger) {
      trigger.addEventListener("click", function () {
        var img = visibleImageIn(trigger);
        if (!img) return;
        lightboxImg.src = img.getAttribute("src") || "";
        lightboxImg.alt = img.getAttribute("alt") || "";
        lightboxCaption.textContent = trigger.getAttribute("data-caption") || img.alt || "";
        lightbox.showModal();
      });
    });
    lightbox.addEventListener("close", function () {
      lightbox.returnValue = "";
    });
  }

  /* 6. Interactive Semantic Serial Highlight Playground */
  var PRESETS = {
    linux: [
      "[2026-12-01T09:12:04.012] U-Boot SPL 2025.04-embedded (DDR4 2048 MiB training OK)",
      "[    0.000000] INFO kernel: Booting Linux 6.12.18-rt24 aarch64 on imx8mp-evk",
      "[    0.184210] INFO serial: 30860000.serial: ttymxc0 at MMIO 0x30860000 (irq=42, 115200 8N1)",
      "[    0.740991] WARN thermal: soc_zone0 passive trip temp=61.2C throttling=none",
      "[    1.182005] ERROR i2c-2: arbitration lost on addr=0x48 ret=-11, bus recovery OK",
      "[    1.520114] INFO systemd[1]: Reached target Multi-User System — ready"
    ],
    rtos: [
      "[00:00:01.004] INFO freertos: scheduler started tick_hz=1000 heap_free=142848",
      "[00:00:01.250] DEBUG sensor_task: imu_odr=400Hz soc_temp=42.8 voltage=3.302 current=0.418",
      "[00:00:01.500] WARN power_mon: rail_3v3 ripple=21mV threshold=25mV status=degraded",
      "[00:00:01.750] INFO rpmsg: channel /dev/ttyRPMSG30 bound core=Cortex-M7",
      "[00:00:02.000] ERROR watchdog: motor_ctrl missed deadline delta_us=14200 — reset armed"
    ],
    mcu: [
      "[0.002] INFO stm32h7: SYSCLK=480MHz Flash=2048KB UID=0x38004A1F",
      "[0.045] DEBUG i2c1: probe 0x48 tmp117 ACK, 0x68 bmi270 ACK, 0x50 eeprom ACK",
      "[0.128] WARN dma1_ch3: uart_rx fifo watermark=75% baud=921600",
      "[0.214] ERROR spi2: crc_mismatch expected=0xC40B actual=0x91FA retry=1",
      "[0.219] INFO spi2: frame retransmit succeeded status=OK"
    ],
    modbus: [
      "[10:15:01.102] INFO rs485: port=/dev/ttyUSB0 115200 8N1 auto_dir=on",
      "[10:15:01.114] DEBUG modbus_rtu: TX 01 03 00 00 00 02 C4 0B (8 bytes)",
      "[10:15:01.129] INFO modbus_rtu: RX 01 03 04 01 AA 0C E6 5A B2 crc=OK",
      "[10:15:01.130] INFO reg[0]=426 (0x01AA) reg[1]=3302 (0x0CE6) status=ready",
      "[10:15:02.115] WARN modbus_rtu: slave=0x04 timeout_ms=250 retry=0"
    ]
  };

  var TOKEN_RE = /(\[[^\]]+\])|\b(ERROR|CRITICAL|FATAL|FAIL(?:ED)?)\b|\b(WARN(?:ING)?)\b|\b(INFO)\b|\b(DEBUG|TRACE)\b|\b(OK|READY|ONLINE|ACK|PASS)\b|(0x[0-9a-fA-F]+)|(\/dev\/[A-Za-z0-9._-]+)|([a-zA-Z_][\w.-]*=)|(\b\d+(?:\.\d+)?(?:[A-Za-z%]+)?\b)/g;

  function renderHighlightedLine(line) {
    var frag = document.createDocumentFragment();
    var last = 0;
    TOKEN_RE.lastIndex = 0;
    var match;
    while ((match = TOKEN_RE.exec(line)) !== null) {
      if (match.index > last) {
        frag.appendChild(document.createTextNode(line.slice(last, match.index)));
      }
      var span = document.createElement("span");
      if (match[1]) span.className = "hl-ts";
      else if (match[2]) span.className = "hl-err";
      else if (match[3]) span.className = "hl-warn";
      else if (match[4]) span.className = "hl-info";
      else if (match[5]) span.className = "hl-dbg";
      else if (match[6]) span.className = "hl-ok";
      else if (match[7]) span.className = "hl-hex";
      else if (match[8]) span.className = "hl-path";
      else if (match[9]) span.className = "hl-key";
      else if (match[10]) span.className = "hl-num";
      span.textContent = match[0];
      frag.appendChild(span);
      last = TOKEN_RE.lastIndex;
    }
    if (last < line.length) {
      frag.appendChild(document.createTextNode(line.slice(last)));
    }
    frag.appendChild(document.createTextNode("\n"));
    return frag;
  }

  var screenCode = document.querySelector("#playgroundOutput code");
  var presetBtns = document.querySelectorAll(".preset-btn");

  function loadPreset(name) {
    if (!screenCode || !PRESETS[name]) return;
    screenCode.textContent = "";
    PRESETS[name].forEach(function (line) {
      screenCode.appendChild(renderHighlightedLine(line));
    });
    presetBtns.forEach(function (btn) {
      btn.classList.toggle("is-active", btn.getAttribute("data-preset") === name);
    });
  }

  presetBtns.forEach(function (btn) {
    btn.addEventListener("click", function () {
      loadPreset(btn.getAttribute("data-preset"));
    });
  });

  var playForm = document.getElementById("playgroundForm");
  var playInput = document.getElementById("playgroundInput");
  if (playForm && playInput && screenCode) {
    playForm.addEventListener("submit", function (e) {
      e.preventDefault();
      var value = playInput.value.trim();
      if (!value) value = playInput.placeholder;
      screenCode.appendChild(renderHighlightedLine(value));
      playInput.value = "";
      var pre = document.getElementById("playgroundOutput");
      if (pre) pre.scrollTop = pre.scrollHeight;
    });
  }

  loadPreset("linux");

  /* 7. Copy-to-clipboard buttons with live region feedback */
  var copyLive = document.getElementById("copyLive");
  document.querySelectorAll(".copy-btn").forEach(function (btn) {
    btn.addEventListener("click", function () {
      var text = btn.getAttribute("data-copy") || "";
      if (!navigator.clipboard || !text) return;
      navigator.clipboard.writeText(text).then(function () {
        var copied = window.TioGuiI18n ? window.TioGuiI18n.t("dl.copied", "Copied") : "Copied";
        var copyLabel = window.TioGuiI18n ? window.TioGuiI18n.t("dl.copy", "Copy") : "Copy";
        btn.textContent = copied;
        if (copyLive) copyLive.textContent = copied + ": " + text;
        setTimeout(function () {
          btn.textContent = copyLabel;
        }, 1600);
      });
    });
  });
})();
