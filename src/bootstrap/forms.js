/* DOM0 form collections: select.options as an editable live
   HTMLOptionsCollection, form.elements (HTMLFormControlsCollection) and the
   form's named and indexed properties, RadioNodeList, fieldset.elements. Built on the first such read, so a realm whose
   script never asks pays nothing for them. platform.js captures every realm
   value this module reads before page script runs and passes them in. */
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateFormCollections", {
  __proto__: null,
  configurable: true,
  value({
    selectionOf,
    selectedIndexOf,
    setSelectedIndex,
    formControlEntry,
    formControls,
    controlType,
    createPrivateSlot,
    collectionPrototypes: [controlsPrototype, radioPrototype, optionsPrototype],
    liveCollection,
    doc,
    Node,
    HTMLInputElement,
    HTMLOptionElement,
    HTMLOptGroupElement,
    domException,
    MapType,
    ownKeys,
    descriptor,
    ProxyType,
    objectCreate,
    defineProperty,
    defineProperties,
    DateType,
  }) {
    /* Loaded after the page may have replaced these globals: build
       errors, promises and platform objects with the constructors
       hardening.js captured. */
    const { TypeError } = globalThis.__tilefinchEventInterfaces;
    /* Hold the form and key, not a stale list of detached nodes. The
       native structural version covers tree changes and name/id/form/type. */
    const lists = createPrivateSlot(),
      isIndex = key => typeof key === "string" && String(key >>> 0) === key &&
        key !== "4294967295",
      controls = form => formControlEntry(form)?.values ?? formControls(form),
      groups = form => {
        const entry = formControlEntry(form);
        if (entry?.names) return entry.names;
        const names = new MapType();
        for (const control of entry?.values ?? formControls(form)) {
          for (const name of [control.id, control.getAttribute?.("name")]) {
            if (!name) continue;
            const group = names.get(name);
            if (!group) names.set(name, [control]);
            else if (group[group.length - 1] !== control) group.push(control);
          }
        }
        if (entry) entry.names = names;
        return names;
      },
      named = (form, name) => {
        const group = groups(form).get(name);
        if (!group || group.length === 1) return group?.[0];
        return group.live ??= liveList(form, name);
      },
      liveList = (form, name) => {
        const all = name === undefined,
          target = objectCreate(all ? controlsPrototype : radioPrototype),
          values = all ? () => controls(form) : () => groups(form).get(name) ?? [],
          namedKey = key => all && typeof key === "string" &&
            key !== "length" && key !== "item" && key !== "namedItem" &&
            !isIndex(key),
          radio = predicate => values().find(control =>
            control instanceof HTMLInputElement && controlType(control) === "radio"
            && predicate(control));
        defineProperty(target, "item", {
          value: index => values()[Number(index) >>> 0] ?? null,
        });
        if (all) defineProperties(target, {
          namedItem: { value: key => named(form, String(key)) ?? null },
          [Symbol.iterator]: { value: () => values()[Symbol.iterator]() },
        });
        else defineProperty(target, "value", {
          get() { return radio(control => control.checked)?.value ?? ""; },
          set(value) {
            value = String(value);
            const chosen = radio(control => control.value === value);
            if (chosen) chosen.checked = true;
          },
        });
        return new ProxyType(target, {
          get(object, key) {
            if (key === "length" || isIndex(key)) return values()[key];
            if (namedKey(key)) {
              const found = named(form, key);
              if (found !== undefined) return found;
            }
            return object[key];
          },
          has(object, key) {
            if (isIndex(key)) return Number(key) < values().length;
            return key === "length" || key in object || (namedKey(key) && groups(form).has(key));
          },
          set(object, key, value) {
            if (all || key !== "value") return false;
            object.value = value;
            return true;
          },
          deleteProperty: () => false,
          defineProperty: () => false,
          preventExtensions: () => false,
          ownKeys(object) {
            const keys = ownKeys(object), count = values().length;
            for (let i = 0; i < count; i++) keys.push(String(i));
            if (all) for (const key of groups(form).keys())
              if (namedKey(key)) keys.push(key);
            return keys;
          },
          getOwnPropertyDescriptor(object, key) {
            const own = descriptor(object, key);
            if (own) return own;
            const index = isIndex(key),
              value = index ? values()[key] : namedKey(key) ? named(form, key) : undefined;
            if (value !== undefined) return {value, configurable:true, enumerable:index};
          },
        });
      },
      publishedFormControls = form => {
        let list = lists.get(form);
        if (!list) lists.set(form, list = form.localName === "fieldset"
          ? liveCollection(() => controls(form)) : liveList(form));
        return list;
      },
      formNamedProperty = (form, key) =>
        isIndex(key) ? controls(form)[key] : named(form, key);
    /* HTMLSelectElement.add and HTMLOptionsCollection.add. */
    const addOption = (select, element, before = null) => {
        if (
          !(element instanceof HTMLOptionElement) &&
          !(element instanceof HTMLOptGroupElement)
        )
          throw new TypeError("Option or optgroup required");
        let reference = null;
        if (typeof before === "number" || (before !== null && !(before instanceof Node)))
          reference = selectionOf(select).options[Number(before)] ?? null;
        else if (before !== null) {
          if (!select.contains(before) || before === select)
            throw domException("Reference is not in this select", "NotFoundError");
          reference = before;
        }
        if (reference) reference.parentNode.insertBefore(element, reference);
        else select.appendChild(element);
      },
      /* remove(long index): an index outside the list removes nothing. */
      removeOptionAt = (select, index) => {
        index = Number(index) | 0;
        const options = selectionOf(select).options;
        if (index >= 0 && index < options.length) options[index].remove();
      },
      appendBlankOptions = (select, count) => {
        const owner = select.ownerDocument || doc,
          fragment = owner.createDocumentFragment();
        for (let made = 0; made < count; made++)
          fragment.appendChild(owner.createElement("option"));
        select.appendChild(fragment);
      },
      /* Setting length truncates, or appends blank options; a growth of more
         than 100,000 does nothing, as in the standard. */
      setOptionsLength = (select, value) => {
        const length = Number(value) >>> 0,
          options = selectionOf(select).options;
        if (length < options.length)
          for (const option of options.slice(length)) option.remove();
        else if (length - options.length <= 100000)
          appendBlankOptions(select, length - options.length);
      },
      setOptionAt = (select, index, value) => {
        if (value === null || value === undefined) {
          removeOptionAt(select, index);
          return;
        }
        if (!(value instanceof HTMLOptionElement))
          throw new TypeError("HTMLOptionsCollection members must be options");
        const options = selectionOf(select).options,
          gap = index - options.length;
        if (gap > 100000) return;
        if (gap >= 0) {
          if (gap > 0) appendBlankOptions(select, gap);
          select.appendChild(value);
        } else if (options[index] !== value)
          options[index].parentNode.replaceChild(value, options[index]);
      },
      /* select.options: one live HTMLOptionsCollection per select, kept on
         the select like selectedOptions. Reads use the select's memoized
         option list, so walking options[i] is linear; writes (length, an
         index, add, remove, selectedIndex) edit the select. */
      optionsCollections = createPrivateSlot(),
      liveOptions = (select) => {
        let collection = optionsCollections.get(select);
        if (collection) return collection;
        const values = () => selectionOf(select).options,
          target = objectCreate(optionsPrototype);
        defineProperties(target, {
          item: { value: (index) => values()[Number(index) >>> 0] ?? null },
          namedItem: {
            value: (name) => {
              name = String(name);
              if (!name) return null;
              return values().find(
                (option) => option.id === name || option.getAttribute("name") === name,
              ) ?? null;
            },
          },
          add: { value: (element, before = null) => addOption(select, element, before) },
          remove: { value: (index) => removeOptionAt(select, index) },
          [Symbol.iterator]: { value: () => values().slice()[Symbol.iterator]() },
        });
        collection = new ProxyType(target, {
          get(object, key) {
            if (key === "length") return values().length;
            if (key === "selectedIndex") return selectedIndexOf(select);
            if (isIndex(key)) return values()[Number(key)];
            if (typeof key === "string" && !(key in object))
              return object.namedItem(key) ?? undefined;
            return object[key];
          },
          set(object, key, value) {
            if (key === "length") setOptionsLength(select, value);
            else if (key === "selectedIndex") setSelectedIndex(select, value);
            else if (isIndex(key)) setOptionAt(select, Number(key), value);
            else object[key] = value;
            return true;
          },
          has(object, key) {
            if (key === "length" || key === "selectedIndex") return true;
            if (isIndex(key)) return Number(key) < values().length;
            return key in object || (typeof key === "string" && !!object.namedItem(key));
          },
          ownKeys(object) {
            const keys = ownKeys(object), list = values(), seen = new MapType();
            for (let i = 0; i < keys.length; i++) seen.set(keys[i], true);
            for (let i = 0; i < list.length; i++) {
              const k = String(i);
              if (!seen.has(k)) { seen.set(k, true); keys.push(k); }
            }
            for (let i = 0; i < list.length; i++) {
              const option = list[i];
              for (const name of [option.id, option.getAttribute("name")]) {
                if (name && !isIndex(name) && !(name in object) && !seen.has(name)) {
                  seen.set(name, true);
                  keys.push(name);
                }
              }
            }
            return keys;
          },
          getOwnPropertyDescriptor(object, key) {
            const own = descriptor(object, key);
            if (own) return own;
            if (isIndex(key)) {
              const index = Number(key), list = values();
              if (index < list.length)
                return { value: list[index], configurable: true, enumerable: true };
            }
            if (typeof key === "string" && !(key in object)) {
              const found = object.namedItem(key);
              if (found)
                return { value: found, configurable: true, enumerable: false };
            }
          },
        });
        optionsCollections.set(select, collection);
        return collection;
      };
    /* Keep typed form conversions off pages that use only text fields. */
    const calendarNumber = (type, value, isCalendarDate) => {
      if (type === "month") {
        const year = Number(value.slice(0, -3)), month = Number(value.slice(-2));
        return year >= 1 && month >= 1 && month <= 12
          ? (year - 1970) * 12 + month - 1 : NaN;
      }
      const dayNumber = date => {
        if (!isCalendarDate(date)) return NaN;
        const d = new DateType(0);
        d.setUTCFullYear(Number(date.slice(0, -6)), Number(date.slice(-5, -3)) - 1,
          Number(date.slice(-2)));
        return d.getTime();
      };
      if (type === "date") return dayNumber(value);
      if (type === "week") {
        const year = value.slice(0, -4), week = Number(value.slice(-2)),
          first = y => {
            const d = dayNumber(y + "-01-04");
            return d - ((new DateType(d).getUTCDay() + 6) % 7) * 86400000;
          },
          start = first(year), next = first(String(Number(year) + 1).padStart(4, "0")),
          chosen = start + (week - 1) * 604800000;
        return week >= 1 && chosen < next ? chosen : NaN;
      }
      const at = type === "time" ? -1 : value.search(/[T ]/),
        [h, m, s = 0] = value.slice(at + 1).split(":").map(Number);
      if (h >= 24 || m >= 60 || s >= 60) return NaN;
      return (at < 0 ? 0 : dayNumber(value.slice(0, at))) +
        Math.round(((h * 60 + m) * 60 + s) * 1000);
    };
    const rangeValue = (input, value, inputNumber) => {
      const lo = inputNumber(input.getAttribute("min")),
        hi = inputNumber(input.getAttribute("max")),
        min = Number.isFinite(lo) ? lo : 0,
        max = Math.max(min, Number.isFinite(hi) ? hi : 100),
        parsed = inputNumber(value), rawStep = input.getAttribute("step");
      let result = Number.isFinite(parsed) ? Math.min(max, Math.max(min, parsed))
        : min / 2 + max / 2;
      if (rawStep?.toLowerCase() !== "any") {
        const n = inputNumber(rawStep), step = n > 0 ? n : 1,
          attr = inputNumber(input.getAttribute("value")),
          base = Number.isFinite(lo) ? lo : Number.isFinite(attr) ? attr : 0,
          units = (result - base) / step, tolerance = 1e-9,
          low = Math.ceil((min - base) / step - tolerance),
          high = Math.floor((max - base) / step + tolerance);
        if (Number.isFinite(units) && low <= high &&
            Math.abs(units - Math.round(units)) > tolerance) {
          const snapped = base + Math.min(high, Math.max(low, Math.round(units))) * step;
          if (Number.isFinite(snapped))
            result = Math.min(max, Math.max(min, Number(snapped.toPrecision(15))));
        }
      }
      return String(result);
    };
    const dateInputString = (type, number) => {
      if (type === "month") {
        const month = Math.trunc(number), year = Math.floor(month / 12) + 1970;
        return year >= 1 && year <= 275760 ? String(year).padStart(4, "0") + "-" +
          String(month - (year - 1970) * 12 + 1).padStart(2, "0") : "";
      }
      const date = new DateType(number), year = date.getUTCFullYear();
      if (!(year >= 1)) return "";
      if (type === "week") {
        /* Thursday determines the ISO week-year. Time within the day is
           irrelevant, including before the Unix epoch. */
        date.setUTCHours(0, 0, 0, 0);
        date.setUTCDate(date.getUTCDate() + 3 - (date.getUTCDay() + 6) % 7);
        const weekYear = date.getUTCFullYear(), first = new DateType(0);
        first.setUTCFullYear(weekYear, 0, 1);
        const week = Math.floor((date - first) / 604800000) + 1;
        return weekYear >= 1 && Number.isFinite(week)
          ? String(weekYear).padStart(4, "0") + "-W" + String(week).padStart(2, "0") : "";
      }
      if (type === "time") {
        const milliseconds = ((date.getTime() % 86400000) + 86400000) % 86400000;
        return new DateType(milliseconds).toISOString().slice(11, -1)
          .replace(/\.?0+$/, "").replace(/:00$/, "");
      }
      const iso = date.toISOString(), rest = iso.slice(iso.indexOf("-") + 1),
        day = String(year).padStart(4, "0") + "-" + rest.slice(0, 5);
      return type === "date" ? day :
        day + "T" + rest.slice(6, -1).replace(/\.?0+$/, "").replace(/:00$/, "");
    };
    const calendarDate = (type, number) => {
      if (type !== "month") return new DateType(number);
      const d = new DateType(0), years = Math.floor(number / 12);
      d.setUTCFullYear(1970 + years, number - years * 12, 1);
      return d;
    };
    const decimalPlaces = (value) => {
      const [mantissa, exp] = String(value).toLowerCase().split("e"),
        point = mantissa.indexOf("."), fraction = point < 0 ? 0 : mantissa.length - point - 1;
      return Math.min(9, Math.max(0, fraction - (Number(exp) || 0)));
    };
    /* Milliseconds a step of one stands for; months count as such. */
    const stepUnits = { __proto__: null, number: 1, range: 1, month: 1,
      date: 86400000, week: 604800000, time: 1000, "datetime-local": 1000 };
    const stepInput = (input, type, count, constraintNumber) => {
      const unit = stepUnits[type], dated = unit > 1 || type === "month",
        attribute = (name) => constraintNumber(type, input.getAttribute(name));
      if (!unit)
        throw domException("Stepping does not apply to this input type", "InvalidStateError");
      const rawStep = input.getAttribute("step");
      if (rawStep?.toLowerCase() === "any")
        throw domException("Stepping is unavailable when step is any", "InvalidStateError");
      const parsed = constraintNumber("number", rawStep),
        step = (parsed > 0 ? parsed : unit === 1000 ? 60 : 1) * unit,
        authored = attribute("value"), current = constraintNumber(type, input.value);
      let min = attribute("min"), max = attribute("max");
      const base = Number.isFinite(min) ? min : Number.isFinite(authored) ? authored
        : type === "week" ? -259200000 : 0;
      if (type === "time") {
        if (!Number.isFinite(min)) min = 0;
        if (!Number.isFinite(max)) max = 86399999;
      }
      const hasMin = Number.isFinite(min), hasMax = Number.isFinite(max);
      const value = Number.isFinite(current) ? current : 0;
      count = Math.trunc(Number(count) || 0);
      const scale = 10 ** Math.max(decimalPlaces(step), decimalPlaces(base),
        decimalPlaces(value), hasMin ? decimalPlaces(min) : 0,
        hasMax ? decimalPlaces(max) : 0),
        stepSize = Math.max(1, Math.round(step * scale)), baseUnits = Math.round(base * scale);
      let units = Math.round(value * scale), remainder = (units - baseUnits) % stepSize;
      if (remainder < 0) remainder += stepSize;
      if (remainder && count > 0) { units += stepSize - remainder; count--; }
      else if (remainder && count < 0) { units -= remainder; count++; }
      units += count * stepSize;
      const low = hasMin ? baseUnits +
          Math.ceil((Math.round(min * scale) - baseUnits) / stepSize) * stepSize : -Infinity,
        high = hasMax ? baseUnits +
          Math.floor((Math.round(max * scale) - baseUnits) / stepSize) * stepSize : Infinity;
      if (low > high) return;
      const result = Math.max(low, Math.min(high, units)) / scale;
      input.value = dated ? dateInputString(type, result) : String(result);
    };
    /* Snapshot after formdata listeners edit the entry list. Call the
       bounded Fetch multipart encoder only for a multipart POST. */
    const submissionLineBreaks = (value) =>
      value.replace(/\r\n|\r|\n/g, "\r\n");
    let submitted = null; // For the navigate event of the submission.
    /* wrap=hard: a textarea's lines hold at most `cols` characters. */
    const hardWrap = (text, cols) => text.split("\n").map((line) => {
      let wrapped = "";
      while (line.length > cols) {
        let at = line.lastIndexOf(" ", cols) + 1;
        if (at) while (line[at] === " ") at++;
        else at = cols - (/[\udc00-\udfff]/.test(line[cols]) && cols > 1);
        if (at >= line.length) break;
        wrapped += line.slice(0, at) + "\n";
        line = line.slice(at);
      }
      return wrapped + line;
    }).join("\n");
    const submissionBody = (form, submitter, FormData, URLSearchParams,
                            fileStates, weakMapGet, String, multipart, submitDialog) => {
      const data = submitted = new FormData(form, submitter);
      const method = String(
        submitter?.getAttribute?.("formmethod") ??
          form.getAttribute("method") ?? "",
      ).toLowerCase();
      if (method === "dialog") {
        submitDialog(form, submitter);
        return null;
      }
      const enctype = String(
        submitter?.getAttribute?.("formenctype") ??
          form.getAttribute("enctype") ?? "",
      ).toLowerCase();
      if (method === "post" && enctype === "multipart/form-data")
        return multipart ? multipart(data) : false;
      const plain = method === "post" && enctype === "text/plain";
      const params = new URLSearchParams();
      let body = "";
      for (const [key, value] of data) {
        const name = submissionLineBreaks(key),
          field = submissionLineBreaks(weakMapGet(fileStates, value)?.name ?? value);
        if (plain) {
          if (name.length + field.length + 3 > 65536 - body.length) return false;
          body += name + "=" + field + "\r\n";
        } else params.append(name, field);
      }
      return plain ? body : params.toString();
    };
    const encodeMultipart = (source, headers, navigationForm, requestBodyByteLimit,
                             encoder, String, RangeError, Uint8Array,
                             Uint8ArrayCtor, Blob, fileName, tilefinchBlobBytes,
                             trustedCryptoRandomFill, defaultHeader) => {
      const limit = navigationForm ? 65536 : requestBodyByteLimit,
        entries = [], random = new Uint8ArrayCtor(navigationForm ? 16 : 18),
        normalizeLineBreaks = (value) => String(value)
          .replace(/\r\n|\r|\n/g, "\r\n");
      let total = 0;
      for (const [name, value] of source) {
        const bytes = value instanceof Blob
          ? tilefinchBlobBytes(value) : encoder.encode(normalizeLineBreaks(value));
        if (bytes.byteLength > limit - total)
          throw new RangeError("FormData body exceeds bounded size");
        entries.push({ name: String(name), value, bytes });
        total += bytes.byteLength;
      }
      const contains = (bytes, text) => {
        const needle = encoder.encode(text);
        if (needle.byteLength > bytes.byteLength) return false;
        outer: for (let at = 0;
             at <= bytes.byteLength - needle.byteLength; at++) {
          for (let index = 0; index < needle.byteLength; index++)
            if (bytes[at + index] !== needle[index]) continue outer;
          return true;
        }
        return false;
      };
      let boundary = "";
      for (let attempt = 0; attempt < 8 && !boundary; attempt++) {
        trustedCryptoRandomFill(random);
        let suffix = "";
        for (let index = 0; index < random.length; index++)
          suffix += random[index].toString(16).padStart(2, "0");
        const candidate = navigationForm ? suffix : "----tilefinch-" + suffix;
        if (!entries.some((entry) => contains(entry.bytes, candidate)))
          boundary = candidate;
      }
      if (!boundary)
        throw new RangeError("Unable to choose multipart boundary");
      if (!navigationForm) defaultHeader(headers, "content-type",
                    "multipart/form-data; boundary=" + boundary);
      const chunks = [];
      total = 0;
      const append = (bytes) => {
        if (!(bytes instanceof Uint8Array)) bytes = encoder.encode(String(bytes));
        if (bytes.byteLength > limit - total)
          throw new RangeError("FormData body exceeds bounded size");
        chunks.push(bytes);
        total += bytes.byteLength;
      },
        quote = (value) => String(value)
          .replaceAll("\r", "%0D")
          .replaceAll("\n", "%0A")
          .replaceAll('"', "%22");
      for (const entry of entries) {
        const { name, value } = entry;
        append("--" + boundary +
          "\r\nContent-Disposition: form-data; name=\"" +
          quote(normalizeLineBreaks(name)) + "\"");
        const filename = fileName(value);
        if (filename !== undefined)
          append('; filename="' + quote(filename) + '"');
        append("\r\n");
        if (value instanceof Blob) {
          const typeGetter = descriptor(Blob.prototype, "type")?.get;
          let mime = "";
          try {
            mime = typeGetter ? typeGetter.call(value) : value.type;
          } catch (_) {
            mime = value.type;
          }
          mime = String(mime || "").replace(/[\r\n]+/g, "");
          append("Content-Type: " + (mime || "application/octet-stream") + "\r\n");
        }
        append("\r\n");
        append(entry.bytes);
        append("\r\n");
      }
      append("--" + boundary + "--\r\n");
      const bytes = new Uint8Array(total);
      let offset = 0;
      for (const chunk of chunks) {
        bytes.set(chunk, offset);
        offset += chunk.byteLength;
      }
      return bytes;
    };
    const queueFormSubmission = (form, submitter, serialized, String, document,
                                 location, HTMLFormElement, navigateTarget,
                                 TilefinchURL, Uint8Array, hooks, user) => {
      const data = submitted;
      submitted = null;
      if (!(form instanceof HTMLFormElement) || serialized === false ||
          serialized == null) return false;
      const given = (name, fallback) => String(
          submitter?.getAttribute?.("form" + name) ??
            form.getAttribute(name) ?? fallback),
        post = given("method", "get").toLowerCase() === "post";
      if (!post && typeof serialized !== "string") return false;
      let url;
      try {
        url = new TilefinchURL(given("action", "") || location.href,
          document.baseURI);
      } catch (_) {
        return false;
      }
      let type = given("enctype", "").toLowerCase();
      if (type === "multipart/form-data")
        /* The encoder's boundary, from the opening delimiter. */
        type += "; boundary=" + (typeof serialized === "string" ? ""
          : String.fromCharCode(...new Uint8Array(serialized, 2, 32)));
      else if (type !== "text/plain")
        type = "application/x-www-form-urlencoded";
      /* A sent form's data takes the place of the action's own query. */
      const href = url._href, parts = url._parts,
        address = post ? href
          : href.slice(0, parts[6]) + "?" + serialized + href.slice(parts[7]),
        target = given("target", "");
      /* A frame's POST (5) or other submission (4); see frames.js. */
      return navigateTarget(target, address, post ? 5 : 4,
        post ? serialized : undefined, post ? type : "") ||
        (!!hooks && (!target || target.toLowerCase() === "_self") &&
         !hooks.submission(address, submitter ?? form, post ? data : null, user));
    };
    return {
      queueFormSubmission,
      encodeMultipart,
      submissionBody, hardWrap,
      calendarNumber,
      calendarDate,
      rangeValue,
      dateInputString,
      stepInput,
      liveOptions,
      addOption,
      removeOptionAt,
      setOptionsLength,
      publishedFormControls,
      formNamedProperty,
    };
  },
});
