(() => {
  const timeline = {};
  Object.defineProperty(timeline, "currentTime", {
    get() {
      return __tilefinchPerformanceNow(6);
    },
    enumerable: true,
    configurable: true,
  });
  Object.defineProperty(document, "timeline", {
    get() {
      return timeline;
    },
    enumerable: true,
    configurable: true,
  });
})();
