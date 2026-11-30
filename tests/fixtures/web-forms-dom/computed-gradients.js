(() => {
  const errors = [], host = document.getElementById("host");
  const check = (name, condition) => { if (!condition) errors.push(name); };
  const read = (value) => {
    host.style.backgroundImage = value;
    return getComputedStyle(host).backgroundImage;
  };
  check("none", read("none") === "none");
  const linear = read("linear-gradient(90deg, rgba(10, 20, 30, 0.5) 0%, blue 100%)");
  check("linear syntax", /^linear-gradient\(90deg, rgba\(10, 20, 30, 0\.50[12]\) 0%, rgb\(0, 0, 255\) 100%\)$/.test(linear));
  const radial = read("repeating-radial-gradient(circle, red 0%, blue 75%)");
  check("radial syntax", /^repeating-radial-gradient\(circle,/.test(radial) && !radial.includes("deg"));
  const mixed = read("linear-gradient(45deg, red, blue), url(/sample.svg), none");
  check("layer order", /^linear-gradient\(45deg, .+\), url\("[^"]*sample\.svg"\), none$/.test(mixed));
  const compact = read("linear-gradient(45deg, red, blue), url(/sample.svg)");
  check("compact layer order", /^linear-gradient\(45deg, .+\), url\("[^"]*sample\.svg"\)$/.test(compact));
  const stops = Array.from({length:8}, (_, i) => "rgba(1,2,3,.5) " + i + "%").join(",");
  const ramp = "linear-gradient(95deg," + stops + ")";
  const long = read([ramp, ramp, ramp].join(","));
  check("full large value", long.length > 640 && long.endsWith(")") &&
    (long.match(/rgba\(/g) || []).length === 24);
  check("long property getter", getComputedStyle(host).getPropertyValue("background-image") === long);
  check("quantized stop round trips", read(compact) === compact);
  globalThis.pocSummary = errors.length ? "FAIL " + errors.join(", ") +
    " long=" + long.length + " mixed=" + mixed + " start=" + long.slice(0, 96) : "OK";
})();
