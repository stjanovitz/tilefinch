/* Constraint validation's checks and messages: which ValidityState flags a
   form control raises and the message validationMessage reports. Built the
   first time a page reads a control's validity or validationMessage or
   asks it to check itself, so a realm that never validates a form pays
   nothing for them. platform.js passes the realm values and control state
   it captured before page script ran; everything else here is read when a
   check runs, exactly as it was when this lived in platform.js. */
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateConstraintValidation", {
  __proto__: null,
  configurable: true,
  value({
    String,
    Number,
    HTMLTextAreaElement,
    textValueTypes,
    numberValueTypes,
    inputNumber,
    constraintNumber,
    controlStateGet,
    userEditedValues,
    controlWillValidate,
    nativeConstraints,
    isChecked,
    radioPeers,
    selectMissing,
    URL,
    RegExp,
  }) {
    const { regExpTest, stringSplit, mathAbs, mathRound,
      isFinite: nativeIsFinite } = globalThis.__tilefinchEventInterfaces;
    const patternMode = (() => {
      try { new RegExp("", "v"); return "v"; }
      catch (_) { return "u"; }
    })();
    const htmlEmailPattern =
        /^[a-z0-9.!#$%&'*+\/=?^_`{|}~-]+@[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)*$/i,
      stripAsciiWhitespace = (text) => {
        let start = 0, end = text.length;
        while (start < end) {
          const c = text[start];
          if (c !== " " && c !== "\t" && c !== "\n" && c !== "\f" && c !== "\r") break;
          start++;
        }
        while (end > start) {
          const c = text[end - 1];
          if (c !== " " && c !== "\t" && c !== "\n" && c !== "\f" && c !== "\r") break;
          end--;
        }
        if (start === 0 && end === text.length) return text;
        let out = "";
        for (let i = start; i < end; i++) out += text[i];
        return out;
      },
      asciiLower = (text) => {
        let out = "";
        for (let i = 0; i < text.length; i++) {
          const code = text.charCodeAt(i);
          out += code >= 65 && code <= 90 ? String.fromCharCode(code + 32) : text[i];
        }
        return out;
      },
      anyEmailFails = (value, pattern) => {
        const parts = stringSplit(value, ",");
        for (let i = 0; i < parts.length; i++)
          if (!regExpTest(pattern, stripAsciiWhitespace(parts[i]))) return true;
        return false;
      },
      controlValidity = (control, only = "valid") => {
        const customError = !!control.__customValidity;
        /* A control no constraint applies to fails none but its message. */
        const script = only === "script";
        const flags = script || control.__handle === undefined ? null :
          nativeConstraints(control.__handle, false);
        if (!script && (flags === null ? !controlWillValidate(control) : flags & 64))
          return { __proto__: null, customError, valid: !customError };
        const edited = controlStateGet(userEditedValues, control),
          value = String(control.value || ""),
          type = asciiLower(String(control.type || "text")),
          all = only === "valid",
          required = (all || only === "valueMissing") && control.required;
        let valueMissing = false;
        if (flags !== null) valueMissing = !!(flags & 1);
        else if (!all && only !== "valueMissing") {
        } else if (type === "radio") {
          if (!isChecked(control)) {
            let groupRequired = required, groupChecked = false;
            for (const item of radioPeers(control)) {
              if (isChecked(item)) { groupChecked = true; break; }
              if (item.required) groupRequired = true;
            }
            valueMissing = groupRequired && !groupChecked;
          }
        } else if (required && type !== "submit" && type !== "image") {
          if (type === "checkbox") valueMissing = !control.checked;
          else if (type === "select-one" || type === "select-multiple")
            valueMissing = selectMissing(control);
          else valueMissing = value === "";
        }
        let patternMismatch = false;
        const pattern = all || script || only === "patternMismatch" ? control.getAttribute("pattern") : null;
        if (value && pattern !== null && textValueTypes.has(type)) {
          try {
            // HTML checks the pattern on its own before anchoring it.
            new RegExp(pattern, patternMode);
            const regex = new RegExp("^(?:" + pattern + ")$", patternMode);
            patternMismatch = type === "email" && control.multiple
              ? anyEmailFails(value, regex)
              : !regExpTest(regex, value);
          } catch (_) {}
        }
        const checkLength = (all || script || only === "tooShort" || only === "tooLong") &&
            (control instanceof HTMLTextAreaElement || textValueTypes.has(type)) &&
            edited !== undefined,
          minimumLength = checkLength ? control.minLength : -1,
          maximumLength = checkLength ? control.maxLength : -1,
          tooShort =
            checkLength && value !== "" && minimumLength >= 0 && value.length < minimumLength,
          tooLong = checkLength && maximumLength >= 0 && value.length > maximumLength;
        let typeMismatch = false;
        if (flags !== null && type !== "url") typeMismatch = !!(flags & 2);
        else if (!all && only !== "typeMismatch" && !(script && type === "url")) {
        } else if (value && type === "email") {
          typeMismatch = control.multiple
            ? anyEmailFails(value, htmlEmailPattern)
            : !regExpTest(htmlEmailPattern, value);
        }
        else if (value && type === "url") {
          try {
            /* The realm's URL reads relative input against the document. */
            typeMismatch = !regExpTest(/^\s*[a-z][a-z0-9+.-]*:/i, value) || !new URL(value);
          } catch (_) {
            typeMismatch = true;
          }
        }
        const numeric = flags === null && value && numberValueTypes.has(type) && (all ||
            only === "rangeUnderflow" || only === "rangeOverflow" || only === "stepMismatch")
            ? constraintNumber(type, value) : NaN,
          bounded = nativeIsFinite(numeric),
          minimum = bounded ? constraintNumber(type, control.getAttribute("min")) : NaN,
          maximum = bounded ? constraintNumber(type, control.getAttribute("max")) : NaN,
          hasMinimum = nativeIsFinite(minimum),
          hasMaximum = nativeIsFinite(maximum),
          periodic = type === "time" && hasMinimum && hasMaximum && maximum < minimum,
          periodicGap = periodic && numeric > maximum && numeric < minimum,
          rangeUnderflow = flags !== null ? !!(flags & 4) : periodic ? periodicGap : hasMinimum && numeric < minimum,
          rangeOverflow = flags !== null ? !!(flags & 8) : periodic ? periodicGap : hasMaximum && numeric > maximum;
        let stepMismatch = !!(flags & 16);
        const stepUnit = type === "date" ? 86400000 : type === "week" ? 604800000
          : type === "time" || type === "datetime-local" ? 1000 : 1,
          rawStep = bounded ? control.getAttribute("step") : null,
          parsedStep = inputNumber(rawStep),
          defaultStep = type === "time" || type === "datetime-local" ? 60 : 1,
          step = !bounded || (rawStep != null && asciiLower(String(rawStep)) === "any") ? NaN
            : (parsedStep > 0 ? parsedStep : defaultStep) * stepUnit;
        if (
          value !== "" &&
          nativeIsFinite(numeric) &&
          nativeIsFinite(step) &&
          step > 0
        ) {
          const valueAttribute = constraintNumber(type, control.getAttribute("value")),
            base = hasMinimum ? minimum : nativeIsFinite(valueAttribute) ? valueAttribute
              : type === "week" ? -259200000 : 0;
          stepMismatch =
            mathAbs(
              (numeric - base) / step - mathRound((numeric - base) / step),
            ) > 1e-9;
        }
        const badInput = edited === 2,
          valid = !(
            valueMissing ||
            patternMismatch ||
            tooShort ||
            tooLong ||
            typeMismatch ||
            rangeUnderflow ||
            rangeOverflow ||
            stepMismatch ||
            customError ||
            badInput
          );
        return {
          valueMissing,
          typeMismatch,
          patternMismatch,
          tooLong,
          tooShort,
          rangeUnderflow,
          rangeOverflow,
          stepMismatch,
          badInput,
          customError,
          valid,
        };
      };
    return {
      controlValidity,
      validationMessage: (control) => {
        const validity = controlValidity(control);
        if (validity.valid || !controlWillValidate(control)) return "";
        if (validity.customError) return control.__customValidity;
        return validity.valueMissing
          ? "Please fill out this field."
          : validity.typeMismatch
            ? "Please enter a valid value."
            : validity.patternMismatch
              ? "Please match the requested format."
              : validity.tooShort
                ? "Please lengthen this text."
                : validity.tooLong
                  ? "Please shorten this text."
                  : validity.rangeUnderflow
                    ? "Value is below the minimum."
                    : validity.rangeOverflow
                      ? "Value is above the maximum."
                      : validity.stepMismatch
                        ? "Please enter a valid step value."
                        : "Invalid value.";
      },
    };
  },
});
