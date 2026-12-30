(() => {
  const domShared = __tilefinchRealmGlobal.__tilefinchDomShared;
  domShared.installLocal = (blobURLs, trustedMapGet, blobStateOf, blobBytes,
    trustedTypedArrayBuffer, TrustedUint8Array, stateFor) => {
    const { TextEncoder, decodeURIComponent } = globalThis;
    const localFile = __tilefinchRealmGlobal.__tilefinchLocalFile;
    if (localFile) {
      delete __tilefinchRealmGlobal.__tilefinchLocalFile;
      const decode = __tilefinchBase64DecodeString;
      domShared.localAction = node => {
        if (node instanceof HTMLInputElement && __tilefinchControlType(node) === "file")
          return localFile(node.__handle);
        if (node.localName !== "a" || !node.hasAttribute("download")) return false;
        const url = node.getAttribute("href") || "";
        let data;
        const blob = trustedMapGet(blobURLs, url);
        if (blob) {
          if (blobStateOf(blob).length > 1048576) return true;
          data = blobBytes(blob);
        } else if (url.startsWith("data:")) {
          const split = url.indexOf(",");
          if (split < 5 || split > 256 || url.length - split > 1398105) return true;
          try {
            const body = url.slice(split + 1);
            if (/;base64$/i.test(url.slice(0, split))) {
              const raw = decode(body);
              data = new TrustedUint8Array(raw.length);
              for (let i=0; i<raw.length; i++) data[i] = raw.charCodeAt(i);
            } else data = new TextEncoder().encode(decodeURIComponent(body));
          } catch { return true; }
        } else return false;
        localFile(node.__handle, node.getAttribute("download"), trustedTypedArrayBuffer(data));
        return true;
      };
    }
    return (node, command, source, time) => {
      if (localFile && source.startsWith("blob:")) {
        const state = stateFor(node);
        const blob = trustedMapGet(blobURLs, source) ||
          (state.blobURL === source && state.blob);
        if (!blob || blobStateOf(blob).length > 1048576) return null;
        const accepted = __tilefinchRequestMedia(node.__handle, command, source, time,
                                    trustedTypedArrayBuffer(blobBytes(blob)));
        if (!accepted) return accepted;
        state.blob = blob;
        state.blobURL = source;
        return true;
      }
      stateFor(node).blob = null;
      return __tilefinchRequestMedia(node.__handle, command, source, time);
    };
  };
})();
