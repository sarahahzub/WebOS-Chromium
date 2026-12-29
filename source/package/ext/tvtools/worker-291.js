// The file name holds the version: a new URL makes Chrome take the new worker after an update. skipWaiting: the New Tab
// page is open before this runs, and the old worker would stay in charge as long as a page of TV Tools is open.
self.addEventListener("install", function () { self.skipWaiting(); });
importScripts("bg.js");
