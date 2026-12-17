(() => {
  const trusted = __tilefinchRealmGlobal.__tilefinchTrustedEventShare;
  const { defineProperty } = Object;
  const toString = String;
  __tilefinchRealmGlobal.__tilefinchBeforeUnload = () => {
    const { Event } = trusted.interfaces();
    const event = trusted.trustedEvent(
      new Event("beforeunload", { cancelable: true }));
    let message = "";
    defineProperty(event, "returnValue", {
      get: () => message, set: value => { message = toString(value); }
    });
    return trusted.dispatchBrowser(__tilefinchRealmGlobal, event) && !message;
  };
})();
