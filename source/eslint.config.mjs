import js from "@eslint/js";
import globals from "globals";

// settings.js and ui.js are plain scripts: the other files use their functions and constants as globals.
const settings = {
  TV_DEFAULTS: "readonly", TV_LOW_MEMORY_MB: "readonly", tvDiscard: "readonly", tvEffective: "readonly",
  tvIsGoogle: "readonly", tvLiteOn: "readonly", tvLoad: "readonly", tvResetMemoryProfile: "readonly",
  tvSave: "readonly", tvUserAgent: "readonly"
};
const ui = { tvEl: "readonly", tvRender: "readonly", tvStatusText: "readonly" };

export default [
  js.configs.recommended,
  {
    files: ["package/ext/tvtools/**/*.js"],
    languageOptions: { ecmaVersion: 2022, sourceType: "script", globals: { ...globals.browser, chrome: "readonly" } },
    rules: {
      "no-empty": ["error", { allowEmptyCatch: true }],
      "no-unused-vars": ["error", { vars: "local", caughtErrors: "none" }]
    }
  },
  { files: ["**/bg.js", "**/worker-*.js"], languageOptions: { globals: { ...globals.serviceworker } } },
  { files: ["**/bg.js", "**/bridge.js", "**/ui.js"], languageOptions: { globals: settings } },
  { files: ["**/options.js", "**/popup.js"], languageOptions: { globals: { ...settings, ...ui } } }
];
