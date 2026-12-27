/* tio-gui GitHub Pages — 6-Language i18n Controller (en, zh-CN, zh-TW, ja, ko, de) */
(function () {
  "use strict";

  var SUPPORTED = ["en", "zh-CN", "zh-TW", "ja", "ko", "de"];
  var LANG_KEY = "tiogui_lang";

  function getDict(lang) {
    var locales = window.TIOGUI_LOCALES || {};
    return locales[lang] || locales.en || {};
  }

  function detectLocale(tag) {
    if (!tag) return "en";
    var low = String(tag).toLowerCase();
    if (low.indexOf("zh-tw") === 0 || low.indexOf("zh-hant") === 0 || low.indexOf("zh-hk") === 0) return "zh-TW";
    if (low.indexOf("zh") === 0) return "zh-CN";
    if (low.indexOf("ja") === 0) return "ja";
    if (low.indexOf("ko") === 0) return "ko";
    if (low.indexOf("de") === 0) return "de";
    return "en";
  }

  function applyLang(lang) {
    if (SUPPORTED.indexOf(lang) < 0) lang = "en";
    document.documentElement.lang = lang;
    var dict = getDict(lang);

    if (dict["meta.title"]) document.title = dict["meta.title"];

    var textNodes = document.querySelectorAll("[data-i18n]");
    for (var i = 0; i < textNodes.length; i++) {
      var key = textNodes[i].getAttribute("data-i18n");
      var val = dict[key];
      if (val) textNodes[i].textContent = val;
    }

    var ariaNodes = document.querySelectorAll("[data-i18n-aria]");
    for (var j = 0; j < ariaNodes.length; j++) {
      var aKey = ariaNodes[j].getAttribute("data-i18n-aria");
      if (dict[aKey]) ariaNodes[j].setAttribute("aria-label", dict[aKey]);
    }

    var altNodes = document.querySelectorAll("[data-i18n-alt]");
    for (var a = 0; a < altNodes.length; a++) {
      var altKey = altNodes[a].getAttribute("data-i18n-alt");
      if (dict[altKey]) altNodes[a].setAttribute("alt", dict[altKey]);
    }

    var metaNodes = document.querySelectorAll("[data-i18n-content]");
    for (var m = 0; m < metaNodes.length; m++) {
      var metaKey = metaNodes[m].getAttribute("data-i18n-content");
      if (dict[metaKey]) metaNodes[m].setAttribute("content", dict[metaKey]);
    }

    var capNodes = document.querySelectorAll("[data-caption-key]");
    for (var k = 0; k < capNodes.length; k++) {
      var cKey = capNodes[k].getAttribute("data-caption-key");
      if (dict[cKey]) capNodes[k].setAttribute("data-caption", dict[cKey]);
    }

    var activeTab = document.querySelector('.hero-tab[aria-selected="true"]');
    if (activeTab) {
      var panel = document.getElementById(activeTab.getAttribute("aria-controls"));
      var trig = panel ? panel.querySelector(".media-trigger") : null;
      var heroCap = document.getElementById("heroCaption");
      if (trig && heroCap) heroCap.textContent = trig.getAttribute("data-caption") || "";
    }

    var matrixTable = document.getElementById("releaseMatrixTable");
    if (matrixTable) {
      if (dict["dl.colArch"]) matrixTable.style.setProperty("--label-2", JSON.stringify(dict["dl.colArch"]));
      if (dict["dl.colFormats"]) matrixTable.style.setProperty("--label-3", JSON.stringify(dict["dl.colFormats"]));
      if (dict["dl.colStatus"]) matrixTable.style.setProperty("--label-4", JSON.stringify(dict["dl.colStatus"]));
    }

    var picker = document.getElementById("langPicker");
    if (picker && picker.value !== lang) picker.value = lang;
  }

  window.TioGuiI18n = {
    applyLang: applyLang,
    t: function (key, fallback) {
      var d = getDict(document.documentElement.lang || "en");
      return d[key] || fallback || "";
    }
  };

  var saved = null;
  try { saved = localStorage.getItem(LANG_KEY); } catch (e) {}
  applyLang(SUPPORTED.indexOf(saved) >= 0 ? saved : detectLocale(navigator.language));

  var picker = document.getElementById("langPicker");
  if (picker) {
    picker.addEventListener("change", function () {
      applyLang(picker.value);
      try { localStorage.setItem(LANG_KEY, picker.value); } catch (e) {}
    });
  }
})();
