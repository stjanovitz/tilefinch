/* Intl polyfill: QuickJS has no Intl, so pages that touch it receive this
   bounded surface: dates, numbers and plurals of the locales in localeRows
   (another locale resolves to en-US, as ECMA-402 does with one it lacks) in
   the time zones of zoneGroups. Lists and display names are English.
   Installed lazily on first access to the Intl global (see
   lazy_bootstrap_properties), or on the first Number or BigInt
   toLocaleString, or Date toLocale*String with locales or options, which
   compat.js routes here. benchmarks/capture-reference.js leaves the same
   locales and zones to the reference browser. */
((caps) => {
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { TypeError, RangeError, WeakMap, Array, Date, claimHooks,
    String: NativeString = String, Number: NativeNumber = Number,
    Object: NativeObject = Object, RegExp: NativeRegExp = RegExp,
    isFinite: nativeIsFinite = Number.isFinite,
    isInteger: nativeIsInteger = Number.isInteger,
    objectIs = Object.is, mathAbs = Math.abs, mathTrunc = Math.trunc } =
    globalThis.__tilefinchEventInterfaces;
  const publish = claimHooks?.();
  const {
    __tilefinchCollationSettings: collationSettings,
    __tilefinchCollationCompare: collationCompare,
    defaultTimeZone: rawTimeZone,
  } = caps,
    defaultTimeZone = typeof rawTimeZone === "string" ? rawTimeZone : "UTC";
  let boundNumberFormat, boundGetCanonicalLocales;
  if (globalThis.Intl === undefined) {
    const localeTag = (value) =>
      String(value === undefined ? "en-US" : value).replace(/_/g, "-");
    /* One row per locale: "parent;<key><value>;...", read on first use. A
       row inherits every key it leaves out.
       Patterns name their fields with one character, the rest is literal:
         1 day, 2 two-digit day, 3 month, 4 two-digit month, 5 short month,
         6 long month, 7 year, 0 two-digit year, 8 short weekday,
         9 long weekday, K hour, H two-digit hour, M minute, S second,
         P day period, Z time zone, * the pattern it wraps.
       Dates with a numeric month: a day-month-year, b day-month, c
       month-year, h and i wrap a and b with a weekday, t is a with a
       two-digit year, r the short style. With a short month name: d, e, f,
       j, k in the same order; with a long one: l, m, n, o, p (left out
       where they are the short ones with the long name). q is the medium
       style, s the full style, g weekday and day, u month, v day, w year, 0 a lone long
       month, 4 day and month where both are two-digit.
       Between date and time: x numeric date, y short name, z long name,
       A full style, B wraps a time with a lone weekday.
       Times: C hour cycle (after the slash, of hour12: true), D and E the 24-hour hour and hour-minute, F with
       seconds, G, H, I their 12-hour forms, J the long style, X day
       periods, ' the time with a zone.
       Numbers: N decimal, O grouping, Q digits that must precede the only
       group, R percent, S minus, T compact suffixes by power of ten, U
       currency symbols (a leading "*": bare codes for the rest), V currency
       placement (0 before, 1 before with a space, 2 after, 3 before the
       sign), ( where accounting shows a minus sign, W Indian grouping, L cardinal and ordinal plural rules.
       Names: _ and $ the long and short months (^ lone short ones), @ and &
       the weekdays (| lone short ones, ~ narrow ones); without the short
       list it is the first three letters. # is the offset prefix and ! the
       zone abbreviations the locale shows (standard/daylight, and what it
       calls them where that differs). */
    const localeRows = {
        __proto__: null,
        en: ";a3/1/7;b3/1;c3/7;d5 1, 7;e5 1;f5 7;g1 8;h8, *;i8, *;j8, *;k8, *" +
          ";x, ;y, ;z at ;B8 *;C12;DH;EH:M;GK P;HK:M P;'* Z;XAM,PM" +
          ";N.;O,;Q1;R%;S-;T3K,6M,9B,12T;V0;L11;#GMT" +
          ";!EST/EDT CST/CDT MST/MDT PST/PDT AKST/AKDT HST/HDT AST/ADT GMT/" +
          ";_January,February,March,April,May,June,July,August,September," +
          "October,November,December" +
          ";@Sunday,Monday,Tuesday,Wednesday,Thursday,Friday,Saturday",
        "en-GB": "en;a2/4/7;b2/4;c4/7;d1 5 7;e1 5;g8 1;i8 *;j8 *;r2/4/7;C23" +
          ";Xam,pm;T3k,6m,9bn,12tn;UUSD=US$,JPY=JP¥" +
          ";!GMT/BST CET/CEST WET/WEST EET/EEST GST/" +
          ";$Jan,Feb,Mar,Apr,May,Jun,Jul,Aug,Sept,Oct,Nov,Dec",
        "en-IE": "en-GB;a1/3/7;b1/3;i8, *;j8, *;k8 *;Xa.m.,p.m." +
          ";T3K,6M,9B,12T;!GMT/IST",
        "en-AU": "en-GB;$Jan,Feb,Mar,Apr,May,June,July,Aug,Sept,Oct,Nov,Dec" +
          ";^Jan,Feb,Mar,Apr,May,Jun,Jul,Aug,Sept,Oct,Nov,Dec;b1/3;i8, *;j8, *;o9 *;p9 *;s9, *;t1/3/0;r1/3/0;C12" +
          ";T3K,6M,9B,12T;U*AUD=$" +
          ";!AWST/ ACST/ACDT AEST/AEDT NZST/NZDT GMT/",
        "en-NZ": "en-GB;a1/4/7;b1/3;h8, 2/4/7;i8, 2/4;j8, *;r2/4/7;C12" +
          ";T3K,6M,9B,12T;UUSD=US$,JPY=JP¥,NZD=$" +
          ";!AWST/ ACST/ACDT AEST/AEDT NZST/NZDT GMT/",
        "en-IN": "en-GB;a1/3/7;i8, *;j8, *;k8, 1 5, 7;p9, 1 6 7;r2/4/0;B8, *" +
          ";C12;T3K,5L,7Cr,12LCr;W1;UJPY=JP¥;!IST/ GST/ GMT/",
        "en-CA": "en;a7-4-2;b4-2;c7-4;g8 1;r7-4-2;Xa.m.,p.m." +
          ";UUSD=US$,JPY=JP¥,CAD=$" +
          ";!EST/EDT CST/CDT MST/MDT PST/PDT AKST/AKDT HST/HDT AST/ADT " +
          "NST/NDT GMT/",
        sv: "en;a7-4-2;b1/3;c7-4;d1 5 7;e1 5;g8 1;i8 *;j8 *;k8 *;r7-4-2" +
          ";x ;y ;z kl. ;C23;Xfm,em;N,;O\u00a0;R \u00a0%;S\u2212" +
          ";T3\u00a0tn,6\u00a0mn,9\u00a0md,12\u00a0bn;V2;L12;(-" +
          ";U*EUR=€,USD=US$,SEK=kr,CAD=CA$,BRL=BR$,MXN=MX$,DKK=Dkr,ILS=₪" +
          ";!CET/CEST WET/WEST EET/EEST GMT/" +
          ";_januari,februari,mars,april,maj,juni,juli,augusti,september," +
          "oktober,november,december" +
          ";$jan.,feb.,mars,apr.,maj,juni,juli,aug.,sep.,okt.,nov.,dec." +
          ";@söndag,måndag,tisdag,onsdag,torsdag,fredag,lördag" +
          ";&sön,mån,tis,ons,tors,fre,lör",
        de: "en;a1.3.7;b1.3.;d1. 5 7;e1. 5;g8, 1.;q2.4.7;r2.4.0;z um ;B8, *" +
          ";C23;DH Uhr;N,;O.;R \u00a0%;L10;(-" +
          ";T6\u00a0Mio.,9\u00a0Mrd.,12\u00a0Bio.;V2;UAUD=AU$" +
          ";!CET/CEST/MEZ/MESZ WET/WEST/WEZ/WESZ EET/EEST/OEZ/OESZ" +
          ";_Januar,Februar,März,April,Mai,Juni,Juli,August,September," +
          "Oktober,November,Dezember" +
          ";$Jan.,Feb.,März,Apr.,Mai,Juni,Juli,Aug.,Sept.,Okt.,Nov.,Dez." +
          ";^Jan,Feb,Mär,Apr,Mai,Jun,Jul,Aug,Sep,Okt,Nov,Dez" +
          ";@Sonntag,Montag,Dienstag,Mittwoch,Donnerstag,Freitag,Samstag" +
          ";&So.,Mo.,Di.,Mi.,Do.,Fr.,Sa.;|So,Mo,Di,Mi,Do,Fr,Sa",
        fr: "en;a2/4/7;b2/4;c4/7;d1 5 7;e1 5;g8 1;h8 *;i8 *;j8 *;k8 *;r2/4/7" +
          ";x ;z à ;C23;DH h;N,;O\u202f;R \u00a0%" +
          ";T3\u00a0k,6\u00a0M,9\u00a0Md,12\u00a0Bn;V2;L23" +
          ";U*EUR=€,USD=$US,GBP=£GB,CAD=$CA,INR=₹,AUD=$AU,KRW=₩,BRL=R$," +
          "MXN=$MX,NZD=$NZ,SGD=$SG,ILS=₪,VND=₫;#UTC;!" +
          ";_janvier,février,mars,avril,mai,juin,juillet,août,septembre," +
          "octobre,novembre,décembre" +
          ";$janv.,févr.,mars,avr.,mai,juin,juil.,août,sept.,oct.,nov.,déc." +
          ";@dimanche,lundi,mardi,mercredi,jeudi,vendredi,samedi" +
          ";&dim.,lun.,mar.,mer.,jeu.,ven.,sam.",
        es: "en;a1/3/7;b1/3;d1 5 7;e1 5;l1 de 6 de 7;m1 de 6;n6 de 7;g8 1;p9, 1 de 6 de 7" +
          ";41/3;z a las ;A, ;B8, *;C23;DK;EK:M;Xa. m.,p. m.;N,;O.;Q2" +
          ";R \u00a0%;T3\u00a0mil,6\u00a0M,12\u00a0B;V2;L30;(-;U*EUR=€,USD=US$,VND=₫" +
          ";!CET/CEST WET/WEST EET/EEST GMT/" +
          ";_enero,febrero,marzo,abril,mayo,junio,julio,agosto,septiembre," +
          "octubre,noviembre,diciembre" +
          ";$ene,feb,mar,abr,may,jun,jul,ago,sept,oct,nov,dic" +
          ";@domingo,lunes,martes,miércoles,jueves,viernes,sábado" +
          ";~D,L,M,X,J,V,S",
        "es-MX": "es;DH;EH:M;r2/4/0;42/4;$ene,feb,mar,abr,may,jun,jul,ago,sep,oct,nov,dic" +
          ";j8 1 de 5;k8, 1 de 5 de 7;o9, 1 de 6;p9, 1 de 6 de 7" +
          ";B8 *;C12;Xa.m.,p.m.;N.;O,;Q1;R%;T3\u00a0k,6\u00a0M,12\u00a0B;V0" +
          ";U*MXN=$;!",
        it: "en;a2/4/7;b2/4;c4/7;d1 5 7;e1 5;g8 1;h8 *;i8 *;j8 *;k8 *" +
          ";z alle ore ;C23;DK;N,;O.;Q2;T3K,6\u00a0Mln,9\u00a0Mld,12\u00a0Bln" +
          ";V2;L34;(-;U*EUR=€,GBP=£,CAD=CA$,AUD=A$,CNY=CN¥,NZD=NZ$,ILS=₪" +
          ";!CET/CEST WET/WEST EET/EEST" +
          ";_gennaio,febbraio,marzo,aprile,maggio,giugno,luglio,agosto," +
          "settembre,ottobre,novembre,dicembre" +
          ";@domenica,lunedì,martedì,mercoledì,giovedì,venerdì,sabato",
        pt: "en;a2/4/7;b2/4;c4/7;d1 de 5 de 7;e1 de 5;f5 de 7;g8, 1;r2/4/7" +
          ";z às ;B8, *;C23;N,;O." +
          ";T3\u00a0mil,6\u00a0mi,9\u00a0bi,12\u00a0tri;V1;L20;(-" +
          ";UUSD=US$,JPY=JP¥,AUD=AU$;!BRT/ AMT/" +
          ";_janeiro,fevereiro,março,abril,maio,junho,julho,agosto,setembro," +
          "outubro,novembro,dezembro" +
          ";$jan.,fev.,mar.,abr.,mai.,jun.,jul.,ago.,set.,out.,nov.,dez." +
          ";@domingo,segunda-feira,terça-feira,quarta-feira,quinta-feira," +
          "sexta-feira,sábado;&dom.,seg.,ter.,qua.,qui.,sex.,sáb.",
        "pt-PT": "pt;d1/4/7;q2/4/7;e1/4;f4/7;l1 de 6 de 7;m1 de 6;n6 de 7;r2/4/0" +
          ";Xa.m.,p.m.;O\u00a0;Q2;T3\u00a0mil,6\u00a0M,9\u00a0mM,12\u00a0Bi" +
          ";V2;L30;!CET/CEST WET/WEST EET/EEST" +
          ";&domingo,segunda,terça,quarta,quinta,sexta,sábado",
        nl: "en;a1-3-7;b1-3;c3-7;d1 5 7;e1 5;g8 1;h8 *;i8 *;j8 *;k8 *" +
          ";r2-4-7;z om ;C23;Xa.m.,p.m.;N,;O.;L10" +
          ";T3K,6\u00a0mln.,9\u00a0mld.,12\u00a0bln.;V3" +
          ";UUSD=US$,JPY=JP¥,CAD=C$,AUD=AU$" +
          ";!CET/CEST WET/WEST EET/EEST EST/EDT CST/CDT MST/MDT PST/PDT " +
          "AKST/AKDT HST//HAST AST/ADT GMT/" +
          ";_januari,februari,maart,april,mei,juni,juli,augustus,september," +
          "oktober,november,december" +
          ";$jan,feb,mrt,apr,mei,jun,jul,aug,sep,okt,nov,dec" +
          ";@zondag,maandag,dinsdag,woensdag,donderdag,vrijdag,zaterdag" +
          ";&zo,ma,di,wo,do,vr,za",
        ja: "en;a7/3/1;b3/1;c7/3;d7年3月1日;e3月1日;f7年3月;u3月;v1日;w7年" +
          ";g1日(8);h*(8);i*(8);j*(8);k*(8);o*9;p*9;q7/4/2;r7/4/2;x ;y ;z " +
          ";B* (8);C23/11;DK時;EK:M;GPK時;HPK:M;X午前,午後" +
          ";T4万,8億,12兆,16京;L00;UJPY=￥,CNY=元;!JST/" +
          ";@日曜日,月曜日,火曜日,水曜日,木曜日,金曜日,土曜日" +
          ";&日,月,火,水,木,金,土",
        zh: "en;a7/3/1;b3/1;c7/3;d7年3月1日;e3月1日;f7年3月;u3月;v1日;w7年" +
          ";g1日8;h*8;i*8;j*8;k*8;r7/3/1;x ;y ;z ;B8*;C23;06;DK时;GPK时;HPK:M" +
          ";'Z *;X上午,下午;T4万,8亿,12万亿;L00" +
          ";UUSD=US$,JPY=JP¥,AUD=AU$,CNY=¥;!" +
          ";_一月,二月,三月,四月,五月,六月,七月,八月,九月,十月,十一月,十二月" +
          ";@星期日,星期一,星期二,星期三,星期四,星期五,星期六" +
          ";&周日,周一,周二,周三,周四,周五,周六;~日,一,二,三,四,五,六",
        ko: "en;a7. 3. 1.;b3. 1.;c7. 3.;d7년 3월 1일;e3월 1일;f7년 3월;u3월" +
          ";v1일;w7년;g1일 (8);h* (8);i* (8);j* (8);k* (8);o* 9;p* 9" +
          ";q7. 3. 1.;x ;y ;z ;B(8) *;DK시;GP K시;HP K:M;JP K시 M분 S초" +
          ";X오전,오후;T3천,4만,8억,12조;L00;UUSD=US$,JPY=JP¥,AUD=AU$;!" +
          ";@일요일,월요일,화요일,수요일,목요일,금요일,토요일" +
          ";&일,월,화,수,목,금,토",
      },
      parsedRows = { __proto__: null },
      parsedRow = (name) => {
        if (parsedRows[name]) return parsedRows[name];
        const [parent, ...fields] = localeRows[name].split(";"),
          row = Object.create(parent ? parsedRow(parent) : null);
        for (const field of fields) row[field[0]] = field.slice(1);
        return (parsedRows[name] = row);
      },
      localeList = (locales) =>
        (Array.isArray(locales) ? locales : [locales])
          .filter((value) => value !== undefined)
          .map((value) => new Locale(value).baseName),
      /* The row serving a canonical tag: its own, else the nearest of its
         language. Traditional Chinese is not the zh row's. */
      localeRow = (tag) => {
        if (/^zh-(?:Hant|TW|HK|MO)/.test(tag)) return null;
        if (tag === "es-US" || tag === "es-419") tag = "es-MX";
        const name = tag in localeRows ? tag
          : /^en-(?!US|PH|PR|GU|VI|AS|MP|UM)[A-Z]{2}/.test(tag) ? "en-GB"
          : /^pt-(?!BR)[A-Z]{2}/.test(tag) ? "pt-PT" : tag.split("-")[0];
        return name in localeRows ? parsedRow(name) : null;
      },
      resolveLocale = (locales) => {
        for (const tag of localeList(locales)) {
          const row = localeRow(tag);
          if (row) return [tag, row];
        }
        return ["en-US", parsedRow("en")];
      },
      currencySymbol = (row, code) => {
        const own = row.U || "",
          at = own.indexOf(code + "=");
        return at >= 0 ? own.slice(at + 4).split(",")[0]
          : own[0] === "*" ? code : currencySymbols[code] || code;
      };
    class Locale {
      constructor(tag) {
        const parts = localeTag(tag).split("-");
        if (!/^[A-Za-z]{2,8}$/.test(parts[0] || ""))
          throw new RangeError("Invalid language tag");
        this.language = parts[0].toLowerCase();
        this.script = "";
        this.region = "";
        for (const part of parts.slice(1)) {
          if (part.length === 1) break;
          if (!this.script && /^[A-Za-z]{4}$/.test(part))
            this.script = part[0].toUpperCase() + part.slice(1).toLowerCase();
          else if (!this.region && /^([A-Za-z]{2}|[0-9]{3})$/.test(part))
            this.region = part.toUpperCase();
        }
        this.baseName = [this.language, this.script, this.region]
          .filter(Boolean)
          .join("-");
      }
      toString() {
        return this.baseName;
      }
      maximize() {
        return new Locale(this.baseName);
      }
      minimize() {
        return new Locale(this.baseName);
      }
    }
    /* Number formatting: grouping, ECMA-402 fraction-digit defaults,
       currency symbols and minor units, percent, compact and scientific
       notation, significant digits and sign display. */
    const currencyDigits = (code) =>
        /^(?:BIF|CLP|DJF|GNF|ISK|JPY|KMF|KRW|PYG|RWF|UGX|UYI|VND|VUV|XAF|XOF|XPF)$/
          .test(code) ? 0
          : /^(?:BHD|IQD|JOD|KWD|LYD|OMR|TND)$/.test(code) ? 3 : 2,
      currencySymbols = {
        __proto__: null,
        USD: "$", EUR: "€", GBP: "£", JPY: "¥", INR: "₹", CNY: "CN¥",
        KRW: "₩", CAD: "CA$", AUD: "A$", MXN: "MX$", BRL: "R$", HKD: "HK$",
        NZD: "NZ$", ILS: "₪", VND: "₫", TWD: "NT$", PHP: "₱", XAF: "FCFA",
      },
      narrowSymbols = {
        __proto__: null,
        USD: "$", CAD: "$", AUD: "$", MXN: "$", HKD: "$", NZD: "$", TWD: "$",
        CNY: "¥", RUB: "₽", UAH: "₴", TRY: "₺", PLN: "zł", THB: "฿",
        NGN: "₦", KZT: "₸", SEK: "kr", NOK: "kr", DKK: "kr",
      },
      compactLong = "3 thousand,6 million,9 billion,12 trillion",
      /* Short unit labels; "" joins the label to the number. */
      unitLabels = {
        __proto__: null,
        percent: "%", celsius: "°C", fahrenheit: "°F", degree: "deg",
        kilometer: " km", meter: " m", centimeter: " cm", millimeter: " mm",
        mile: " mi", foot: " ft", inch: " in", kilogram: " kg", gram: " g",
        pound: " lb", liter: " L", milliliter: " mL", second: " sec",
        minute: " min", hour: " hr", millisecond: " ms", byte: " byte",
        kilobyte: " kB", megabyte: " MB", gigabyte: " GB",
        "kilometer-per-hour": " km/h", "mile-per-hour": " mph",
      },
      choice = (options, key, allowed, fallback) => {
        const value = options[key];
        if (value === undefined) return fallback;
        const text = String(value);
        if (!allowed.includes(text))
          throw new RangeError("Value " + text + " out of range for " + key);
        return text;
      },
      digitOption = (options, key, minimum, maximum, fallback) => {
        const value = options[key];
        if (value === undefined) return fallback;
        const number = Math.floor(Number(value));
        if (!(number >= minimum && number <= maximum))
          throw new RangeError(key + " value is out of range.");
        return number;
      },
      /* A decimal as [digits, exponent], value = 0.digits x 10^exponent,
         from the shortest round-trip text of a number (as ICU formats) or
         a BigInt's digits; zero is ["", 1]. */
      decimalOf = (value) => {
        let text = String(value), exponent = 0;
        const e = text.indexOf("e");
        if (e >= 0) {
          exponent = Number(text.slice(e + 1));
          text = text.slice(0, e);
        }
        const point = text.indexOf(".");
        let digits = text.replace(".", "");
        exponent += point < 0 ? text.length : point;
        const leading = digits.length - digits.replace(/^0+/, "").length;
        digits = digits.slice(leading).replace(/0+$/, "");
        return digits ? [digits, exponent - leading] : ["", 1];
      },
      /* Keeps `keep` leading digits, rounding half away from zero. */
      roundDecimal = ([digits, exponent], keep) => {
        if (keep >= digits.length) return [digits, exponent];
        if (keep < 0) return ["", 1];
        let kept = digits.slice(0, keep);
        if (digits.charCodeAt(keep) >= 53) {
          let at = kept.length - 1;
          while (at >= 0 && kept[at] === "9") at--;
          if (at < 0) {
            kept = "1";
            exponent++;
          } else
            kept = kept.slice(0, at) +
              String.fromCharCode(kept.charCodeAt(at) + 1);
        }
        kept = kept.replace(/0+$/, "");
        return kept ? [kept, exponent] : ["", 1];
      },
      /* Plain digits with at least `fraction` fraction digits. */
      plainDecimal = ([digits, exponent], fraction) => {
        const integer = exponent <= 0 ? "0"
            : digits.slice(0, exponent).padEnd(exponent, "0"),
          shown = (exponent < 0 ? "0".repeat(-exponent) + digits
            : digits.slice(exponent)).padEnd(fraction, "0");
        return shown ? integer + "." + shown : integer;
      };
    class NumberFormat {
      /* The bound format closes over the formatter: a private field, not a
         WeakMap entry whose value reaches its key, lets the two be freed. */
      #format;
      #row;
      constructor(locales, options = {}) {
        [this.locale, this.#row] = resolveLocale(locales);
        options = options === undefined ? {} : Object(options);
        const r = (this.resolved = {});
        r.style = choice(options, "style",
          ["decimal", "percent", "currency", "unit"], "decimal");
        if (options.currency !== undefined) {
          r.currency = String(options.currency).toUpperCase();
          if (!/^[A-Z]{3}$/.test(r.currency))
            throw new RangeError("Invalid currency code : " + options.currency);
        } else if (r.style === "currency")
          throw new TypeError("Currency code is required with currency style.");
        if (r.style === "currency") {
          r.currencyDisplay = choice(options, "currencyDisplay",
            ["symbol", "narrowSymbol", "code", "name"], "symbol");
          r.currencySign = choice(options, "currencySign",
            ["standard", "accounting"], "standard");
        }
        if (r.style === "unit") {
          if (options.unit === undefined)
            throw new TypeError("Unit is required with unit style.");
          r.unit = String(options.unit);
          r.unitDisplay = choice(options, "unitDisplay",
            ["short", "narrow", "long"], "short");
        }
        r.notation = choice(options, "notation",
          ["standard", "scientific", "engineering", "compact"], "standard");
        if (r.notation === "compact")
          r.compactDisplay = choice(options, "compactDisplay",
            ["short", "long"], "short");
        r.minimumIntegerDigits =
          digitOption(options, "minimumIntegerDigits", 1, 21, 1);
        const significant = options.minimumSignificantDigits !== undefined ||
            options.maximumSignificantDigits !== undefined,
          fractional = options.minimumFractionDigits !== undefined ||
            options.maximumFractionDigits !== undefined,
          defaultMinimum = r.style === "currency" && r.notation !== "compact"
            ? currencyDigits(r.currency) : 0,
          defaultMaximum = r.style === "currency" && r.notation !== "compact"
            ? defaultMinimum : r.style === "percent" ? 0 : 3;
        if (significant) {
          r.minimumSignificantDigits =
            digitOption(options, "minimumSignificantDigits", 1, 21, 1);
          r.maximumSignificantDigits = digitOption(options,
            "maximumSignificantDigits", r.minimumSignificantDigits, 21, 21);
        } else if (fractional || r.notation !== "compact") {
          let minimum = digitOption(options, "minimumFractionDigits", 0, 100,
              undefined),
            maximum = digitOption(options, "maximumFractionDigits", 0, 100,
              undefined);
          if (minimum === undefined)
            minimum = Math.min(defaultMinimum, maximum ?? defaultMinimum);
          else if (maximum === undefined)
            maximum = Math.max(defaultMaximum, minimum);
          else if (minimum > maximum)
            throw new RangeError("maximumFractionDigits value is out of range.");
          r.minimumFractionDigits = minimum;
          r.maximumFractionDigits = maximum ?? Math.max(defaultMaximum, minimum);
        } else r.compactRounding = true;
        const grouping = options.useGrouping;
        r.useGrouping = grouping === undefined
          ? (r.notation === "compact" ? "min2" : "auto")
          : grouping === true || grouping === "true" ? "always"
          : grouping === false || grouping === "false" ? false
          : choice({ grouping }, "grouping", ["min2", "auto", "always"]);
        r.signDisplay = choice(options, "signDisplay",
          ["auto", "never", "always", "exceptZero", "negative"], "auto");
      }
      /* The digits of a decimal per the rounding options. */
      _digits(decimal) {
        const r = this.resolved;
        let minimum = r.minimumSignificantDigits,
          maximum = r.maximumSignificantDigits;
        if (r.compactRounding) {
          if (decimal[1] >= 3)
            return plainDecimal(roundDecimal(decimal, decimal[1]), 0);
          minimum = 1;
          maximum = 2;
        }
        if (maximum === undefined)
          return plainDecimal(roundDecimal(decimal,
            decimal[1] + r.maximumFractionDigits), r.minimumFractionDigits);
        const rounded = roundDecimal(decimal, maximum);
        return plainDecimal(rounded, minimum - rounded[1]);
      }
      formatToParts(value) {
        const r = this.resolved,
          row = this.#row,
          parts = [],
          add = (type, text) => parts.push({ type, value: text });
        let number = typeof value === "bigint" ? value : Number(value),
          negative, digits = null, exponent = 0, suffix = "", decimal = null;
        if (typeof number === "bigint") {
          negative = number < 0n;
          decimal = decimalOf(negative ? -number : number);
        } else {
          negative = number < 0 || Object.is(number, -0);
          if (Number.isFinite(number)) decimal = decimalOf(Math.abs(number));
        }
        if (decimal) {
          if (r.style === "percent" && decimal[0]) decimal[1] += 2;
          const shifted = (by) => [decimal[0], decimal[0] ? decimal[1] - by : 1];
          if (r.notation === "compact" && decimal[0]) {
            /* The largest power of ten the locale names; rounding up to the
               next one moves on to it. */
            const steps = (r.compactDisplay === "long" && row.L === "11"
              ? compactLong : row.T).split(",");
            let power = 0;
            digits = this._digits(decimal);
            for (const step of steps) {
              const next = parseInt(step);
              if (power + digits.split(".")[0].length <= next) break;
              power = next;
              suffix = step.slice(String(next).length);
              digits = this._digits(shifted(power));
            }
          } else if ((r.notation === "scientific" ||
                      r.notation === "engineering") && decimal[0]) {
            exponent = decimal[1] - 1;
            if (r.notation === "engineering")
              exponent -= ((exponent % 3) + 3) % 3;
            digits = this._digits(shifted(exponent));
            if (digits.indexOf(".") > (r.notation === "engineering" ? 3 : 1) ||
                (!digits.includes(".") &&
                 digits.length > (r.notation === "engineering" ? 3 : 1))) {
              exponent += r.notation === "engineering" ? 3 : 1;
              digits = this._digits(shifted(exponent));
            }
          } else digits = this._digits(decimal);
        }
        const zero = digits !== null && !/[1-9]/.test(digits),
          sign = Number.isNaN(number) ? ""
            : r.signDisplay === "never" ? ""
            : r.signDisplay === "always" ? (negative ? "-" : "+")
            : r.signDisplay === "exceptZero"
              ? (zero ? "" : negative ? "-" : "+")
            : r.signDisplay === "negative" ? (negative && !zero ? "-" : "")
            : negative ? "-" : "",
          accounting = sign === "-" && r.currencySign === "accounting",
          code = r.currency,
          display = r.currencyDisplay,
          symbol = r.style !== "currency" ? ""
            : display === "code" ? code
            : display === "name" ? ""
            : (display === "narrowSymbol" && narrowSymbols[code]) ||
              currencySymbol(row, code),
          before = symbol && row.V !== "2",
          signLast = before && row.V === "3" && !suffix,
          addSign = () => {
            if (!sign) return;
            if (sign === "-") add("minusSign", row.S);
            else add("plusSign", sign);
          };
        if (accounting) add("literal", "(");
        else if (!signLast) addSign();
        if (before) {
          add("currency", symbol);
          if (row.V !== "0" || /\p{L}$/u.test(symbol))
            add("literal", "\u00a0");
          if (signLast && !accounting) addSign();
        }
        if (digits === null)
          add(Number.isNaN(number) ? "nan" : "infinity",
            Number.isNaN(number) ? "NaN" : "∞");
        else {
          const point = digits.indexOf("."),
            integer = (point < 0 ? digits : digits.slice(0, point))
              .padStart(r.minimumIntegerDigits, "0"),
            grouped = r.useGrouping !== false && integer.length >
              (r.useGrouping === "min2" ? 4
                : r.useGrouping === "always" ? 3 : 2 + Number(row.Q)),
            groups = grouped
              ? integer.replace(row.W ? /\B(?=(\d\d)*\d{3}$)/g
                : /\B(?=(\d{3})+$)/g, ",").split(",")
              : [integer];
          groups.forEach((group, at) => {
            if (at) add("group", row.O);
            add("integer", group);
          });
          if (point >= 0) {
            add("decimal", row.N);
            add("fraction", digits.slice(point + 1));
          }
        }
        if (suffix) {
          const text = suffix.trimStart();
          if (text !== suffix)
            add("literal", suffix.slice(0, suffix.length - text.length));
          add("compact", text);
        }
        if (r.notation === "scientific" || r.notation === "engineering") {
          add("exponentSeparator", "E");
          if (exponent < 0) add("exponentMinusSign", row.S);
          add("exponentInteger", String(Math.abs(exponent)));
        }
        if (r.style === "percent") {
          if (row.R !== "%") add("literal", "\u00a0");
          add("percentSign", "%");
        }
        if (symbol && !before)
          add("literal", "\u00a0"), add("currency", symbol);
        if (r.style === "currency" && display === "name")
          add("literal", " "), add("currency", code);
        if (r.style === "unit") {
          const label = unitLabels[r.unit] ?? " " + r.unit;
          if (label[0] === " ") add("literal", " ");
          add("unit", label.trimStart());
        }
        if (accounting) add("literal", ")");
        return parts;
      }
      /* ECMA-402: format is an accessor returning a bound function. */
      get format() {
        return this.#format ??= (value) => {
          let text = "";
          for (const part of this.formatToParts(value)) text += part.value;
          return text;
        };
      }
      resolvedOptions() {
        const r = this.resolved,
          compact = r.compactRounding,
          result = { locale: this.locale, numberingSystem: "latn" };
        for (const key of [
          "style", "currency", "currencyDisplay", "currencySign", "unit",
          "unitDisplay", "minimumIntegerDigits", "minimumFractionDigits",
          "maximumFractionDigits", "minimumSignificantDigits",
          "maximumSignificantDigits", "useGrouping", "notation",
          "compactDisplay", "signDisplay",
        ]) {
          const value = compact && key.endsWith("FractionDigits") ? 0
            : compact && key === "minimumSignificantDigits" ? 1
            : compact && key === "maximumSignificantDigits" ? 2 : r[key];
          if (value !== undefined) result[key] = value;
        }
        result.roundingIncrement = 1;
        result.roundingMode = "halfExpand";
        result.roundingPriority = compact ? "morePrecision" : "auto";
        result.trailingZeroDisplay = "auto";
        return result;
      }
      static supportedLocalesOf(locales) {
        return localeList(locales).filter((tag) => localeRow(tag) !== null);
      }
    }
    class PluralRules {
      #rule;
      constructor(locales, options = {}) {
        const [locale, row] = resolveLocale(locales);
        this.locale = locale;
        this.#rule = row.L;
        this.options = options || {};
      }
      select(value) {
        const n = Math.abs(Number(value)),
          [cardinal, ordinal] = this.#rule;
        if (this.options.type === "ordinal") {
          const mod10 = n % 10,
            teen = n % 100 - mod10 === 10;
          if (ordinal === "0" || (teen && ordinal < "3")) return "other";
          if (ordinal === "3") return n === 1 ? "one" : "other";
          if (ordinal === "4")
            return [8, 11, 80, 800].includes(n) ? "many" : "other";
          return mod10 === 1 || (mod10 === 2 && ordinal === "2") ? "one"
            : ordinal === "2" ? "other"
            : mod10 === 2 ? "two" : mod10 === 3 ? "few" : "other";
        }
        if (cardinal === "0") return "other";
        const minF =
            this.options.minimumFractionDigits === undefined
              ? 0
              : Number(this.options.minimumFractionDigits),
          maxF =
            this.options.maximumFractionDigits === undefined
              ? Math.max(minF, 3)
              : Number(this.options.maximumFractionDigits);
        let fraction = Number.isFinite(n)
          ? n.toFixed(Math.min(20, Math.max(0, maxF))).split(".")[1] || ""
          : "";
        while (fraction.length > minF && fraction.endsWith("0"))
          fraction = fraction.slice(0, -1);
        const visible = fraction.length;
        return (cardinal === "2" ? n < 2 : n === 1 && visible === 0) ? "one"
          : cardinal > "1" && n && visible === 0 && n % 1000000 === 0 ? "many"
          : "other";
      }
      resolvedOptions() {
        const seen = {},
          type = this.options.type || "cardinal",
          rules = new PluralRules(this.locale, { type });
        for (const sample of [1, 2, 3, 5, 8, 1000000])
          seen[rules.select(sample)] = true;
        return {
          locale: this.locale,
          type,
          pluralCategories: ["few", "one", "many", "two", "other"]
            .filter((name) => seen[name]),
        };
      }
      static supportedLocalesOf(locales) {
        return NumberFormat.supportedLocalesOf(locales);
      }
    }
    /* The default time zone is the one Date's local-time methods use; the
       host hands it over through a temporary global
       (js_runtime_bootstrap.c). Local fields come from Date itself, so
       formatting agrees with Date for every instant, DST included. */
    const hostZone = defaultTimeZone,
      dateProto = Date.prototype,
      localOffset = dateProto.getTimezoneOffset,
      utcTime = dateProto.getTime,
      two = (value) => String(value).padStart(2, "0"),
      /* Daylight time by rule: "first year:start/end", latest era first,
         each end as month.earliest day.weekday.minutes, the weekday on or
         after that day and the minutes in standard time ("u": in UTC). An
         era without ends has no daylight time. */
      zoneRules = {
        __proto__: null,
        U: "2007:2.8.0.120/10.1.0.60;1987:3.1.0.120/9.25.0.60",
        E: "1996:2.25.0.u60/9.25.0.u60",
        A: "2008:9.1.0.120/3.1.0.120;2007:9.25.0.120/2.25.0.120" +
          ";2006:9.25.0.120/3.1.0.120;2001:9.25.0.120/2.25.0.120",
        N: "2008:8.24.0.120/3.1.0.120;2007:8.24.0.120/2.15.0.120" +
          ";1990:9.1.0.120/2.15.0.120",
        C: "2023:8.2.0.0/3.2.0.-60;2022:8.9.0.0/3.2.0.-60" +
          ";2019:8.2.0.0/3.2.0.-60",
        M: "2023:;2002:3.1.0.120/9.25.0.60",
        I: "2013:2.23.5.120/9.25.0.60",
        G: "2023:3.24.5.0/9.25.4.1380",
        L: "1993:2.25.0.0/9.25.0.-60",
        H: "2013:2.8.0.0/10.1.0.0",
      },
      /* Zones by shared rules: "name,abbreviations,minutes east of UTC,
         daylight rule,zones". The name leaves out "Standard Time". */
      zoneGroups =
        "Eastern,EST/EDT,-300,U,America/New_York America/Toronto " +
        "America/Detroit America/Indianapolis America/Louisville " +
        "America/Nassau America/Port-au-Prince America/Iqaluit;" +
        "Eastern,EST/,-300,,America/Panama America/Jamaica America/Cancun " +
        "America/Cayman;" +
        "Central,CST/CDT,-360,U,America/Chicago America/Winnipeg " +
        "America/Menominee America/Matamoros;" +
        "Central,CST/CDT,-360,M,America/Mexico_City America/Monterrey " +
        "America/Merida;" +
        "Central,CST/,-360,,America/Regina America/Costa_Rica " +
        "America/Guatemala America/El_Salvador America/Tegucigalpa " +
        "America/Managua America/Belize;" +
        "Mountain,MST/MDT,-420,U,America/Denver America/Edmonton " +
        "America/Boise America/Ciudad_Juarez;" +
        "Mountain,MST/,-420,,America/Phoenix;Yukon Time,,-420,,America/Whitehorse;" +
        "Mexican Pacific,,-420,M,America/Mazatlan;" +
        "Mexican Pacific,,-420,,America/Hermosillo;" +
        "Pacific,PST/PDT,-480,U,America/Los_Angeles America/Vancouver " +
        "America/Tijuana;" +
        "Alaska,AKST/AKDT,-540,U,America/Anchorage America/Juneau;" +
        "Hawaii-Aleutian,HST/,-600,,Pacific/Honolulu;" +
        "Atlantic,AST/ADT,-240,U,America/Halifax America/Moncton " +
        "Atlantic/Bermuda;" +
        "Atlantic,AST/,-240,,America/Puerto_Rico America/Santo_Domingo " +
        "America/Barbados America/Port_of_Spain America/Martinique " +
        "America/Curacao America/Aruba America/Guadeloupe " +
        "America/St_Lucia America/Antigua America/Dominica;" +
        "Newfoundland,NST/NDT,-210,U,America/St_Johns;" +
        "Cuba,,-300,H,America/Havana;" +
        "Brasilia,BRT/,-180,,America/Sao_Paulo America/Bahia " +
        "America/Fortaleza America/Recife America/Belem;" +
        "Amazon,AMT/,-240,,America/Manaus America/Cuiaba;" +
        "Argentina,,-180,,America/Buenos_Aires America/Cordoba;" +
        "Chile,,-240,C,America/Santiago;" +
        "Colombia,,-300,,America/Bogota;Peru,,-300,,America/Lima;" +
        "Ecuador Time,,-300,,America/Guayaquil;" +
        "Venezuela Time,,-240,,America/Caracas;" +
        "Bolivia Time,,-240,,America/La_Paz;" +
        "Uruguay,,-180,,America/Montevideo;" +
        "Paraguay,,-180,,America/Asuncion;" +
        "Greenland,,-120,E,America/Godthab;" +
        "Greenwich Mean Time/British Summer Time,GMT/BST,0,E,Europe/London;" +
        "Greenwich Mean Time/Irish Standard Time,GMT/IST,0,E,Europe/Dublin;" +
        "Greenwich Mean Time,GMT/,0,,Atlantic/Reykjavik Africa/Abidjan " +
        "Africa/Accra Africa/Dakar Africa/Bamako Africa/Monrovia;" +
        "Western European,WET/WEST,0,E,Europe/Lisbon Atlantic/Canary " +
        "Atlantic/Madeira Atlantic/Faeroe;" +
        "Azores,,-60,E,Atlantic/Azores;" +
        "Central European,CET/CEST,60,E,Europe/Paris Europe/Berlin " +
        "Europe/Madrid Europe/Rome Europe/Amsterdam Europe/Brussels " +
        "Europe/Vienna Europe/Zurich Europe/Stockholm Europe/Oslo " +
        "Europe/Copenhagen Europe/Prague Europe/Warsaw Europe/Budapest " +
        "Europe/Belgrade Europe/Zagreb Europe/Ljubljana Europe/Bratislava " +
        "Europe/Sarajevo Europe/Skopje Europe/Tirane Europe/Luxembourg " +
        "Europe/Malta Europe/Monaco Europe/Gibraltar Europe/Andorra " +
        "Europe/Podgorica Europe/San_Marino Europe/Vaduz " +
        "Europe/Vatican Arctic/Longyearbyen;" +
        "Central European,CET/,60,,Africa/Algiers Africa/Tunis;" +
        "Eastern European,EET/EEST,120,E,Europe/Athens Europe/Helsinki " +
        "Europe/Kiev Europe/Bucharest Europe/Sofia Europe/Riga " +
        "Europe/Tallinn Europe/Vilnius Asia/Nicosia;" +
        "Eastern European,EET/EEST,120,G,Africa/Cairo;" +
        "Eastern European,EET/EEST,120,L,Asia/Beirut;" +
        "Eastern European,EET/,120,,Africa/Tripoli Europe/Kaliningrad;" +
        "Israel,,120,I,Asia/Jerusalem;" +
        "South Africa,,120,,Africa/Johannesburg;" +
        "Central Africa Time,,120,,Africa/Harare Africa/Khartoum " +
        "Africa/Maputo Africa/Lusaka Africa/Kigali Africa/Windhoek " +
        "Africa/Gaborone;" +
        "West Africa Time,,60,,Africa/Lagos Africa/Kinshasa Africa/Luanda " +
        "Africa/Douala Africa/Brazzaville Africa/Libreville " +
        "Africa/Niamey Africa/Ndjamena Africa/Porto-Novo;" +
        "East Africa Time,,180,,Africa/Nairobi Africa/Addis_Ababa " +
        "Africa/Kampala Africa/Dar_es_Salaam Africa/Mogadishu " +
        "Africa/Djibouti Indian/Antananarivo;" +
        "Moscow,,180,,Europe/Moscow Europe/Minsk;" +
        "Türkiye,,180,,Europe/Istanbul;" +
        "Arabian,,180,,Asia/Riyadh Asia/Baghdad Asia/Kuwait Asia/Qatar " +
        "Asia/Bahrain Asia/Aden;" +
        ",,180,,Asia/Amman Asia/Damascus;,,60,,Africa/Casablanca;" +
        "Iran,,210,,Asia/Tehran;" +
        "Gulf,GST/,240,,Asia/Dubai Asia/Muscat;" +
        "Azerbaijan,,240,,Asia/Baku;Georgia,,240,,Asia/Tbilisi;" +
        "Armenia,,240,,Asia/Yerevan;Mauritius,,240,,Indian/Mauritius;" +
        "Samara,,240,,Europe/Samara;Afghanistan Time,,270,,Asia/Kabul;" +
        "Pakistan,,300,,Asia/Karachi;Uzbekistan,,300,,Asia/Tashkent;" +
        "Kazakhstan Time,,300,,Asia/Almaty;" +
        "Yekaterinburg,,300,,Asia/Yekaterinburg;" +
        "Maldives Time,,300,,Indian/Maldives;" +
        "India,IST/,330,,Asia/Calcutta Asia/Colombo;" +
        "Nepal Time,,345,,Asia/Katmandu;Bangladesh,,360,,Asia/Dhaka;" +
        "Omsk,,360,,Asia/Omsk;Myanmar Time,,390,,Asia/Rangoon;" +
        "Indochina Time,,420,,Asia/Bangkok Asia/Saigon Asia/Phnom_Penh " +
        "Asia/Vientiane;" +
        "Western Indonesia Time,,420,,Asia/Jakarta;" +
        "Krasnoyarsk,,420,,Asia/Krasnoyarsk Asia/Novosibirsk;" +
        "China,,480,,Asia/Shanghai Asia/Macau;" +
        "Hong Kong,,480,,Asia/Hong_Kong;Singapore,,480,,Asia/Singapore;" +
        "Taiwan,,480,,Asia/Taipei;Philippine,,480,,Asia/Manila;" +
        "Malaysia Time,,480,,Asia/Kuala_Lumpur;" +
        "Irkutsk,,480,,Asia/Irkutsk;" +
        "Ulaanbaatar,,480,,Asia/Ulaanbaatar;" +
        "Australian Western,AWST/,480,,Australia/Perth;" +
        "Japan,JST/,540,,Asia/Tokyo;Korean,,540,,Asia/Seoul Asia/Pyongyang;" +
        "Yakutsk,,540,,Asia/Yakutsk;" +
        "Australian Central,ACST/,570,,Australia/Darwin;" +
        "Australian Central,ACST/ACDT,570,A,Australia/Adelaide;" +
        "Australian Eastern,AEST/,600,,Australia/Brisbane;" +
        "Australian Eastern,AEST/AEDT,600,A,Australia/Sydney " +
        "Australia/Melbourne Australia/Hobart;" +
        "Vladivostok,,600,,Asia/Vladivostok;" +
        "Chamorro,,600,,Pacific/Guam;" +
        "Papua New Guinea Time,,600,,Pacific/Port_Moresby;" +
        "New Caledonia,,660,,Pacific/Noumea;" +
        "New Zealand,NZST/NZDT,720,N,Pacific/Auckland;" +
        "Kamchatka,,720,,Asia/Kamchatka;Fiji,,720,,Pacific/Fiji;" +
        "Tonga,,780,,Pacific/Tongatapu;Samoa,,780,,Pacific/Apia;" +
        "Tahiti Time,,-600,,Pacific/Tahiti;" +
        "American Samoa,,-660,,Pacific/Pago_Pago",
      /* Other names of those zones. */
      zoneAliases =
        " us/eastern=America/New_York us/central=America/Chicago" +
        " us/mountain=America/Denver us/arizona=America/Phoenix" +
        " us/pacific=America/Los_Angeles us/alaska=America/Anchorage" +
        " us/hawaii=Pacific/Honolulu us/michigan=America/Detroit" +
        " canada/eastern=America/Toronto canada/central=America/Winnipeg" +
        " canada/mountain=America/Edmonton canada/pacific=America/Vancouver" +
        " canada/atlantic=America/Halifax" +
        " canada/newfoundland=America/St_Johns" +
        " america/indiana/indianapolis=America/Indianapolis" +
        " america/kentucky/louisville=America/Louisville" +
        " america/montreal=America/Toronto" +
        " america/argentina/buenos_aires=America/Buenos_Aires" +
        " america/argentina/cordoba=America/Cordoba" +
        " america/nuuk=America/Godthab brazil/east=America/Sao_Paulo" +
        " asia/kolkata=Asia/Calcutta asia/kathmandu=Asia/Katmandu" +
        " asia/ho_chi_minh=Asia/Saigon asia/yangon=Asia/Rangoon" +
        " asia/tel_aviv=Asia/Jerusalem asia/istanbul=Europe/Istanbul" +
        " europe/kyiv=Europe/Kiev europe/belfast=Europe/London" +
        " atlantic/faroe=Atlantic/Faeroe australia/act=Australia/Sydney" +
        " australia/nsw=Australia/Sydney australia/canberra=Australia/Sydney" +
        " australia/victoria=Australia/Melbourne" +
        " australia/queensland=Australia/Brisbane" +
        " australia/west=Australia/Perth est5edt=America/New_York" +
        " cst6cdt=America/Chicago mst7mdt=America/Denver" +
        " pst8pdt=America/Los_Angeles est=America/Panama mst=America/Phoenix" +
        " hst=Pacific/Honolulu gb=Europe/London eire=Europe/Dublin" +
        " cet=Europe/Brussels met=Europe/Brussels eet=Europe/Athens" +
        " wet=Europe/Lisbon poland=Europe/Warsaw portugal=Europe/Lisbon" +
        " turkey=Europe/Istanbul w-su=Europe/Moscow egypt=Africa/Cairo" +
        " israel=Asia/Jerusalem iran=Asia/Tehran japan=Asia/Tokyo" +
        " prc=Asia/Shanghai roc=Asia/Taipei rok=Asia/Seoul" +
        " hongkong=Asia/Hong_Kong singapore=Asia/Singapore" +
        " nz=Pacific/Auckland ",
      utcZones =
        /^(?:etc\/)?(?:utc|uct|gmt|gmt[+-]?0|universal|zulu|greenwich)$/i,
      offsetZone = /^([+-])(\d{2})(?::?(\d{2}))?$/,
      knownZones = { __proto__: null },
      /* The listed zone of that name, whatever its case, or null. */
      listedZone = (name) => {
        const key = name.toLowerCase(),
          known = knownZones[key];
        if (known) return known;
        const alias = zoneAliases.indexOf(" " + key + "=");
        if (alias >= 0) {
          const from = alias + key.length + 2;
          return listedZone(
            zoneAliases.slice(from, zoneAliases.indexOf(" ", from)));
        }
        for (const group of zoneGroups.split(";")) {
          const fields = group.split(","),
            at = (" " + fields[4] + " ").toLowerCase()
              .indexOf(" " + key + " ");
          if (at < 0) continue;
          return (knownZones[key] = {
            id: fields[4].slice(at, at + key.length),
            name: fields[0],
            short: fields[1].split("/"),
            standard: Number(fields[2]),
            rule: zoneRules[fields[3]],
            summer: /[UANIH]/.test(fields[3])
              ? " Daylight Time" : " Summer Time",
          });
        }
        return null;
      },
      hostRecord = () => ({
        ...(utcZones.test(hostZone) ? { standard: 0, utc: true }
          : listedZone(hostZone)),
        id: hostZone,
        host: true,
      }),
      resolveZone = (value) => {
        if (value === undefined) return hostRecord();
        const text = String(value);
        if (utcZones.test(text)) return { id: "UTC", standard: 0, utc: true };
        if (text.toLowerCase() === hostZone.toLowerCase()) return hostRecord();
        const offset = offsetZone.exec(text);
        if (offset && Number(offset[2]) < 24 && Number(offset[3] || 0) < 60) {
          const minutes = Number(offset[2]) * 60 + Number(offset[3] || 0),
            sign = minutes ? offset[1] : "+";
          return { id: sign + offset[2] + ":" + (offset[3] || "00"),
            standard: sign === "-" ? -minutes : minutes };
        }
        const listed = listedZone(text);
        if (listed) return listed;
        /* Etc/GMT+5 is five hours behind. */
        const etc = /^etc\/gmt([+-])(\d\d?)$/i.exec(text);
        if (etc && Number(etc[2]) <= (etc[1] === "-" ? 14 : 12))
          return { id: "Etc/GMT" + etc[1] + etc[2],
            standard: Number(etc[2]) * (etc[1] === "-" ? 60 : -60) };
        /* A name in a real area may be a zone the table lacks: accept it as
           UTC rather than fail the page. */
        if (!/^(?:Africa|America|Antarctica|Arctic|Asia|Atlantic|Australia|Brazil|Canada|Chile|Europe|Indian|Mexico|Pacific|US)(?:\/[A-Za-z0-9_+-]+)+$/i
            .test(text))
          throw new RangeError("Invalid time zone specified: " + text);
        return { id: text, standard: 0 };
      },
      dayTime = 86400000,
      /* When a rule's end falls in `year`, in standard local time. */
      switchTime = (end, year, standard) => {
        const [month, first, weekday, minutes] = end.split("."),
          day = Date.UTC(year, month, first),
          late = (Number(weekday) + 7 - new Date(day).getUTCDay()) % 7;
        return day + late * dayTime + 60000 * (minutes[0] === "u"
          ? Number(minutes.slice(1)) + standard : Number(minutes));
      },
      /* Minutes east of UTC for this instant in a resolved zone. A zone
         keeps the switches of the year it was last asked for. */
      zoneOffset = (zone, time) => {
        if (zone.host) return -localOffset.call(new Date(time));
        if (!zone.rule) return zone.standard;
        const local = time + zone.standard * 60000,
          year = new Date(local).getUTCFullYear();
        if (zone.year !== year) {
          const era = zone.rule.split(";")
              .find((entry) => year >= parseInt(entry)),
            [start, end] = era ? era.slice(5).split("/") : "";
          zone.year = year;
          zone.start = end ? switchTime(start, year, zone.standard) : Infinity;
          zone.end = end ? switchTime(end, year, zone.standard) : Infinity;
        }
        const daylight = zone.start <= zone.end
          ? local >= zone.start && local < zone.end
          : local >= zone.start || local < zone.end;
        return zone.standard + (daylight ? 60 : 0);
      },
      zoneName = (zone, offset, style, row) => {
        const magnitude = Math.abs(offset),
          hours = Math.floor(magnitude / 60),
          rest = magnitude % 60,
          sign = offset < 0 ? (row["#"] === "UTC" ? "\u2212" : row.S) : "+",
          daylight = offset !== zone.standard,
          observed = zone.rule && zone.start !== Infinity,
          short = /^short/.test(style);
        if (zone.utc && (style === "short" || style === "long"))
          return short || row.L !== "11" ? "UTC" : "Coordinated Universal Time";
        if (!style.endsWith("Offset")) {
          if (zone.name && !short && row.L === "11") {
            if (style === "longGeneric" && observed && !/\//.test(zone.name))
              return zone.name + " Time";
            const [first, second] = zone.name.split("/");
            return daylight
              ? second || first + zone.summer
              : / Time$/.test(first) ? first : first + " Standard Time";
          }
          if (zone.short && short) {
            const shown = row["!"].split(" ").map((entry) => entry.split("/"))
              .find((entry) => entry[0] === zone.short[0]);
            if (shown && zone.short[0]) {
              if (style === "shortGeneric" && observed)
                return shown[0].replace(/S(?=T$)/, "");
              if (!daylight) return shown[2] || shown[0];
              if (shown[1] === zone.short[1]) return shown[3] || shown[1];
            }
          }
        }
        return row["#"] + sign + (short
          ? hours + (rest ? ":" + two(rest) : "")
          : two(hours) + ":" + two(rest));
      },
      dateFields = ["weekday", "year", "month", "day"],
      timeFields = ["hour", "minute", "second"],
      longName = (pattern) => pattern.replace("5", "6"),
      /* The pattern (see localeRows) for one set of options. */
      datePattern = (row, o) => {
        const { dateStyle, weekday, year, month, day } = o,
          wrapped = (wrap, pattern) => wrap.replace("*", () => pattern),
          long = row.l || longName(row.d),
          weekdayLast = /^\*/.test(row.p),
          full = row.p ? wrapped(row.p, long) : wrapped(longName(row.k).replace("8", "9"), long);
        if (dateStyle)
          return dateStyle === "full" ? row.s ? wrapped(row.s, long) : full
            : dateStyle === "long" ? long
            : dateStyle === "medium" ? row.q || row.d
            : row.r || row.a.replace("7", "0");
        let pattern;
        if (month === "numeric" || month === "2-digit") {
          pattern = day ? year ? year === "2-digit" && row.t || row.a : row.b
            : year ? row.c : row.u || "3";
          if (weekday)
            pattern = wrapped(weekday === "long" && weekdayLast
              ? row.p : year ? row.h : row.i, pattern);
          if (row[4] && !year && day === "2-digit" && month === day)
            return row[4];
        } else if (month) {
          const wide = month === "long";
          pattern = day ? year ? wide ? long : row.d
              : wide ? row.m || longName(row.e) : row.e
            : year ? wide ? row.n || longName(row.f) : row.f
            : wide ? row[0] || row.u || "6" : row.u || "5";
          if (weekday) {
            /* A long name on either side takes the long pattern. */
            const own = (weekday === "long" || (wide && !weekdayLast)) &&
              (year ? row.p : row.o);
            pattern = wrapped(own || (year ? row.k : row.j), pattern);
            if (wide) pattern = longName(pattern);
            else pattern = pattern.replace("6", "5");
            if (weekday !== "long") pattern = pattern.replace("9", "8");
          }
        } else if (weekday && day && !year) pattern = row.g;
        else
          pattern = [weekday && "8", day && (row.v || "1"),
            year && (row.w || "7")].filter(Boolean).join(" ");
        if (weekday === "long") pattern = pattern.replace("8", "9");
        if (day === "2-digit") pattern = pattern.replace("1", "2");
        if (month === "2-digit") pattern = pattern.replace("3", "4");
        if (year === "2-digit") pattern = pattern.replace("7", "0");
        return pattern;
      },
      timePattern = (row, o, twelve) => {
        const { timeStyle } = o,
          hour = timeStyle ? "numeric" : o.hour,
          minute = timeStyle || o.minute,
          second = timeStyle ? timeStyle !== "short" : o.second,
          long = timeStyle === "long" || timeStyle === "full";
        if (!hour)
          return minute ? second ? "M:S" : "M" : second ? "S" : "";
        let pattern = !minute ? twelve ? row.G : row.D
          : twelve ? row.H : row.E;
        if (second)
          pattern = long && row.J || (twelve ? row.I : row.F) ||
            pattern.replace("M", "M:S");
        /* A bare hour beside two-digit minutes drops the locale's own
           padding. */
        return hour === "2-digit" ? pattern.replace("K", "H")
          : minute === "2-digit" && second !== "numeric" && !o.timeZoneName &&
              row.C !== "12" && (o.day || o.month || !o.weekday)
            ? pattern.replace("H", "K") : pattern;
      },
      formatPattern = (row, o, twelve) => {
        const date = datePattern(row, o),
          time = timePattern(row, o, twelve),
          { dateStyle, timeStyle, month } = o,
          zone = o.timeZoneName || timeStyle === "long" || timeStyle === "full";
        if (!date) return zone && time ? row["'"].replace("*", () => time)
          : time || (zone ? "Z" : "");
        const long = dateStyle === "long" || month === "long",
          full = dateStyle === "full" || (long && o.weekday && o.year);
        let tail = time;
        if (zone) tail = time ? row["'"].replace("*", () => time) : "Z";
        if (!tail) return date;
        if (time && !dateStyle && !month && o.weekday && !o.day && !o.year)
          return row.B.replace("*", () => tail)
            .replace("8", o.weekday === "long" ? "9" : "8");
        return date + (full && row.A || (full || long ? row.z
          : dateStyle === "medium" || (month && !/^(?:num|2)/.test(month))
            ? row.y : row.x)) + tail;
      };
    class DateTimeFormat {
      #format;
      #row;
      #zone;
      #pattern;
      constructor(locales, options = {}) {
        const [locale, row] = resolveLocale(locales);
        this.locale = locale;
        this.#row = row;
        if (options === null) throw new TypeError("Invalid date options");
        const resolved = {__proto__:null};
        let components = false;
        for (const key of [
          "weekday", "era", "year", "month", "day", "dayPeriod",
          ...timeFields, "fractionalSecondDigits",
          "timeZoneName",
          "dateStyle",
          "timeStyle",
        ]) {
          const value = options[key];
          if (value === undefined) continue;
          if (key === "dateStyle" || key === "timeStyle") {
            const style = String(value);
            if (!["full","long","medium","short"].includes(style))
              throw new RangeError("Invalid date/time style");
            resolved[key] = style;
          } else {
            components = true;
            if (key !== "era" && key !== "dayPeriod" && key !== "fractionalSecondDigits")
              resolved[key] = String(value);
          }
        }
        if (components && (resolved.dateStyle || resolved.timeStyle))
          throw new TypeError("Cannot combine styles and individual date/time fields");
        if (
          !resolved.dateStyle &&
          !resolved.timeStyle &&
          ![...dateFields, ...timeFields].some((key) => resolved[key])
        )
          resolved.year = resolved.month = resolved.day = "numeric";
        const cycle = options.hourCycle;
        this.hour12 =
          options.hour12 !== undefined
            ? !!options.hour12
            : cycle === undefined
              ? row.C[0] === "1"
              : cycle === "h12" || cycle === "h11";
        const twelve = row.C.split("/")[1];
        this.hourCycle = options.hour12 === undefined && cycle !== undefined
          ? String(cycle)
          : this.hour12 ? "h" + (twelve || "12") : "h23";
        this.#zone = resolveZone(options.timeZone);
        this.timeZone = this.#zone.id;
        this.options = resolved;
      }
      formatToParts(value) {
        const time = utcTime.call(
          value === undefined
            ? new Date()
            : value instanceof Date
              ? value
              : new Date(Number(value)),
        );
        if (!Number.isFinite(time)) throw new RangeError("Invalid time value");
        const row = this.#row,
          o = this.options,
          offset = zoneOffset(this.#zone, time),
          shifted = new Date(time + offset * 60000),
          pattern = this.#pattern ??= formatPattern(row, o, this.hour12),
          alone = pattern.length === 1,
          parts = [],
          month = shifted.getUTCMonth(),
          day = shifted.getUTCDate(),
          year = shifted.getUTCFullYear(),
          weekday = shifted.getUTCDay(),
          hour = shifted.getUTCHours(),
          minute = shifted.getUTCMinutes(),
          second = shifted.getUTCSeconds(),
          cycle = this.hourCycle,
          shownHour = cycle === "h11" ? hour % 12
            : cycle === "h12" ? hour % 12 || 12
            : cycle === "h24" ? hour || 24 : hour,
          /* A name of its list, cut to three letters where the locale has
             no short list. */
          named = (index, long, short, lone, style) => {
            const list = (alone && row[lone]) || row[short],
              name = (style === "long" || !list ? row[long] : list)
                .split(",")[index];
            return style === "long" ? name
              : style === "narrow"
                ? long === "@" && row["~"] ? row["~"].split(",")[index]
                  : name[0].toUpperCase()
              : list ? name : name.slice(0, 3);
          },
          bare = (code) => pattern === code ||
            (row.J && /^(?:long|full)$/.test(o.timeStyle) &&
              pattern.includes(row.J)),
          field = (code) => {
            switch (code) {
            case "1": return ["day", day];
            case "2": return ["day", two(day)];
            case "3": return ["month", month + 1];
            case "4": return ["month", two(month + 1)];
            case "5":
              return ["month", named(month, "_", "$", "^",
                o.month === "narrow" ? "narrow" : "short")];
            case "6": return ["month", named(month, "_", "$", "^", "long")];
            case "7": return ["year", year];
            case "0": return ["year", two(year % 100)];
            case "8":
              return ["weekday", named(weekday, "@", "&", "|",
                o.weekday === "narrow" ? "narrow" : "short")];
            case "9": return ["weekday", named(weekday, "@", "&", "|", "long")];
            case "K": return ["hour", shownHour];
            case "H": return ["hour", two(shownHour)];
            case "M":
              return ["minute", bare("M") ? minute : two(minute)];
            case "S":
              return ["second", bare("S") ? second : two(second)];
            case "P": return ["dayPeriod", row.X.split(",")[hour < 12 ? 0 : 1]];
            case "Z":
              return ["timeZoneName", zoneName(this.#zone, offset,
                o.timeZoneName || (o.timeStyle === "full" ? "long" : "short"),
                row)];
            }
            return null;
          };
        let literal = "";
        for (const code of pattern) {
          const part = field(code);
          if (!part) {
            literal += code;
            continue;
          }
          if (literal) parts.push({ type: "literal", value: literal });
          literal = "";
          parts.push({ type: part[0], value: String(part[1]) });
        }
        if (literal) parts.push({ type: "literal", value: literal });
        return parts;
      }
      /* ECMA-402: format is an accessor returning a function bound to this
         formatter, so `dates.map(formatter.format)` works. */
      get format() {
        return this.#format ??= (value) =>
          this.formatToParts(value)
            .map((part) => part.value)
            .join("");
      }
      resolvedOptions() {
        const result = {
            locale: this.locale,
            calendar: "gregory",
            numberingSystem: "latn",
            timeZone: this.timeZone,
          },
          o = this.options;
        if (o.hour !== undefined || o.timeStyle !== undefined) {
          result.hourCycle = this.hourCycle;
          result.hour12 = this.hour12;
        }
        for (const key in o) result[key] = o[key];
        return result;
      }
      static supportedLocalesOf(locales) {
        return NumberFormat.supportedLocalesOf(locales);
      }
    }
    const callable = (Ctor) => {
      const value = function (...args) {
        return new Ctor(...args);
      };
      value.prototype = Ctor.prototype;
      Object.setPrototypeOf(value, Ctor);
      return value;
    };
    boundNumberFormat = callable(NumberFormat);
    boundGetCanonicalLocales = (locales) => localeList(locales);
    globalThis.Intl = {
      Locale,
      NumberFormat: boundNumberFormat,
      PluralRules,
      DateTimeFormat: callable(DateTimeFormat),
      getCanonicalLocales: boundGetCanonicalLocales,
    };
    /* Number and Date toLocale*String format through these classes, not
       through whatever the page's Intl global holds (compat.js). Date's
       options default as ECMA-402 ToDateTimeOptions does. */
    const dateKeys = ["weekday", "year", "month", "day"],
      timeKeys = ["dayPeriod", "hour", "minute", "second",
        "fractionalSecondDigits"];
    publish?.("__tilefinchLocaleFormat", {
      __proto__: null,
      number: (value, locales, options) =>
        new NumberFormat(locales, options).format(value),
      date: (time, locales, options, required, defaults) => {
        if (!nativeIsFinite(time)) return "Invalid Date";
        const source = options === undefined ? { __proto__: null } : NativeObject(options),
          merged = { __proto__: null };
        for (const key of [...dateKeys, "era", ...timeKeys, "timeZoneName",
          "dateStyle", "timeStyle", "hour12", "hourCycle", "timeZone"]) {
          const value = source[key];
          if (value !== undefined) merged[key] = value;
        }
        if ((required === "date" && merged.timeStyle !== undefined) ||
            (required === "time" && merged.dateStyle !== undefined))
          throw new TypeError("Incompatible locale style");
        let needDefaults = merged.dateStyle === undefined &&
          merged.timeStyle === undefined;
        if (required !== "time" && dateKeys.some((key) => key in merged))
          needDefaults = false;
        if (required !== "date" && timeKeys.some((key) => key in merged))
          needDefaults = false;
        if (needDefaults && defaults !== "time")
          merged.year = merged.month = merged.day = "numeric";
        if (needDefaults && defaults !== "date")
          merged.hour = merged.minute = merged.second = "numeric";
        return new DateTimeFormat(locales, merged).format(time);
      },
    });
  }
  const resolveCanonicalLocales = boundGetCanonicalLocales ||
      ((locales) => globalThis.Intl.getCanonicalLocales(locales)),
    ResolvedNumberFormat = boundNumberFormat || globalThis.Intl.NumberFormat;
  if (typeof globalThis.Intl.Collator !== "function") {
    const canonicalLocale = (value) => {
        const text = String(value === undefined ? "en-US" : value).replace(
          /_/g,
          "-",
        );
        if (!/^[A-Za-z]{2,8}(?:-[A-Za-z0-9]{1,8})*$/.test(text))
          throw new RangeError("Invalid language tag");
        return text;
      },
      /* CanonicalizeLocaleList: a tag, an Intl.Locale, or a list of them,
         which any other object is by its length. */
      supportedLocales = (locales) => {
        if (locales === undefined) return [];
        const single =
          locales === null ||
          typeof locales === "string" ||
          (locales.length === undefined &&
            typeof locales.language === "string");
        return (single
          ? [locales]
          : /* A hole is no locale. */
            Array.prototype.filter.call(locales, () => true)
        ).map(
          (value) => {
            if (
              value === null ||
              (typeof value !== "string" && typeof value !== "object")
            )
              throw new TypeError("Incorrect locale information provided");
            return canonicalLocale(value);
          },
        );
      };
    /* The sort settings are bits js_collation.c assigns; it also orders the
       strings, as it does for String.prototype.localeCompare. */
    class TilefinchCollator {
      constructor(locales, options) {
        this._settings = collationSettings(locales, options);
        this.locale = supportedLocales(locales)[0] || "en-US";
        this._boundCompare = null;
      }
      get compare() {
        if (!this._boundCompare) {
          const settings = this._settings;
          this._boundCompare = (left, right) =>
            collationCompare(left, right, settings);
        }
        return this._boundCompare;
      }
      resolvedOptions() {
        const settings = this._settings;
        return {
          locale: this.locale,
          usage: settings & 64 ? "search" : "sort",
          sensitivity: ["variant", "accent", "case", "base"][settings & 3],
          ignorePunctuation: (settings & 32) !== 0,
          collation: "default",
          numeric: (settings & 4) !== 0,
          caseFirst: settings & 16 ? "upper" : settings & 8 ? "lower" : "false",
        };
      }
      static supportedLocalesOf(locales) {
        return supportedLocales(locales);
      }
    }
    const Collator = function (...args) {
      return new TilefinchCollator(...args);
    };
    Collator.prototype = TilefinchCollator.prototype;
    Object.setPrototypeOf(Collator, TilefinchCollator);
    globalThis.Intl.Collator = Collator;
  }
  {
    /* Only report locales with data for the particular service. */
    const supportedLocales = (locales) =>
        (Array.isArray(locales) ? locales : [locales])
          .filter((value) => value !== undefined)
          .map((value) => String(value).replace(/_/g, "-"))
          .filter((tag) => /^en(?:-|$)/i.test(tag)),
      localeOf = (locales) => supportedLocales(locales)[0] || "en-US";
    if (typeof Intl.RelativeTimeFormat !== "function") {
      // Same language coverage as NumberFormat. Each row holds auto words,
      // long, short and narrow patterns; a missing style inherits the prior
      // one. Only split the selected row, never expand a locale catalogue.
      // Units are in relativeUnits order. Auto: 0,-1,+1,-2,+2. Numeric:
      // past|future for one, then (when different) the pair for other.
      const relativeUnits = ["second","minute","hour","day","week","month","quarter","year"];
      const relativeData = {
        __proto__: null,
        "en": [
          "now;this minute;this hour;today|yesterday|tomorrow;this week|last week|next week;this month|last month|next month;this quarter|last quarter|next quarter;this year|last year|next year~now;this minute;this hour;today|yesterday|tomorrow;this wk.|last wk.|next wk.;this mo.|last mo.|next mo.;this qtr.|last qtr.|next qtr.;this yr.|last yr.|next yr.",
          "# second ago|in # second|# seconds ago|in # seconds;# minute ago|in # minute|# minutes ago|in # minutes;# hour ago|in # hour|# hours ago|in # hours;# day ago|in # day|# days ago|in # days;# week ago|in # week|# weeks ago|in # weeks;# month ago|in # month|# months ago|in # months;# quarter ago|in # quarter|# quarters ago|in # quarters;# year ago|in # year|# years ago|in # years",
          "# sec. ago|in # sec.;# min. ago|in # min.;# hr. ago|in # hr.;# day ago|in # day|# days ago|in # days;# wk. ago|in # wk.;# mo. ago|in # mo.;# qtr. ago|in # qtr.|# qtrs. ago|in # qtrs.;# yr. ago|in # yr.",
          "#s ago|in #s;#m ago|in #m;#h ago|in #h;#d ago|in #d;#w ago|in #w;#mo ago|in #mo;#q ago|in #q;#y ago|in #y",
        ],
        "de": [
          "jetzt;in dieser Minute;in dieser Stunde;heute|gestern|morgen|vorgestern|übermorgen;diese Woche|letzte Woche|nächste Woche;diesen Monat|letzten Monat|nächsten Monat;dieses Quartal|letztes Quartal|nächstes Quartal;dieses Jahr|letztes Jahr|nächstes Jahr",
          "vor # Sekunde|in # Sekunde|vor # Sekunden|in # Sekunden;vor # Minute|in # Minute|vor # Minuten|in # Minuten;vor # Stunde|in # Stunde|vor # Stunden|in # Stunden;vor # Tag|in # Tag|vor # Tagen|in # Tagen;vor # Woche|in # Woche|vor # Wochen|in # Wochen;vor # Monat|in # Monat|vor # Monaten|in # Monaten;vor # Quartal|in # Quartal|vor # Quartalen|in # Quartalen;vor # Jahr|in # Jahr|vor # Jahren|in # Jahren",
          "vor # Sek.|in # Sek.;vor # Min.|in # Min.;vor # Std.|in # Std.;vor # Tag|in # Tag|vor # Tagen|in # Tagen;vor # Woche|in # Woche|vor # Wochen|in # Wochen;vor # Monat|in # Monat|vor #\u00a0Monaten|in # Monaten;vor # Quart.|in # Quart.;vor # Jahr|in # Jahr|vor # Jahren|in # Jahren",
          "vor # s|in # s;vor # m|in # m;vor # Std.|in # Std.;vor # Tag|in # Tag|vor # Tagen|in # Tagen;vor # Wo.|in # Wo.;vor #\u00a0Monat|in # Monat|vor # Monaten|in # Monaten;vor # Q|in # Q;vor # Jahr|in # Jahr|vor # Jahren|in # Jahren",
        ],
        "es": [
          "ahora;este minuto;esta hora;hoy|ayer|mañana|anteayer|pasado mañana;esta semana|la semana pasada|la próxima semana;este mes|el mes pasado|el próximo mes;este trimestre|el trimestre pasado|el próximo trimestre;este año|el año pasado|el próximo año~ahora;este minuto;esta hora;hoy|ayer|mañana|anteayer|pasado mañana;esta sem.|sem. ant.|próx. sem.;este mes|el mes pasado|el próximo mes;este trimestre|el trimestre pasado|el próximo trimestre;este año|el año pasado|el próximo año",
          "hace # segundo|dentro de # segundo|hace # segundos|dentro de # segundos;hace # minuto|dentro de # minuto|hace # minutos|dentro de # minutos;hace # hora|dentro de # hora|hace # horas|dentro de # horas;hace # día|dentro de # día|hace # días|dentro de # días;hace # semana|dentro de # semana|hace # semanas|dentro de # semanas;hace # mes|dentro de # mes|hace # meses|dentro de # meses;hace # trimestre|dentro de # trimestre|hace # trimestres|dentro de # trimestres;hace # año|dentro de # año|hace # años|dentro de # años",
          "hace # s|dentro de # s;hace # min|dentro de # min;hace # h|dentro de # h;hace # d|dentro de # d;hace # sem.|dentro de # sem.;hace # m|dentro de # m;hace # trim.|dentro de # trim.;hace # a|dentro de # a",
        ],
        "fr": [
          "maintenant;cette minute-ci;cette heure-ci;aujourd’hui|hier|demain|avant-hier|après-demain;cette semaine|la semaine dernière|la semaine prochaine;ce mois-ci|le mois dernier|le mois prochain;ce trimestre|le trimestre dernier|le trimestre prochain;cette année|l’année dernière|l’année prochaine~maintenant;cette minute-ci;cette heure-ci;aujourd’hui|hier|demain|avant-hier|après-demain;cette semaine|la semaine dernière|la semaine prochaine;ce mois-ci|le mois dernier|le mois prochain;ce trimestre|le trimestre dernier|le trimestre prochain;cette année|l’an dernier|l’an prochain",
          "il y a # seconde|dans # seconde|il y a # secondes|dans # secondes;il y a # minute|dans # minute|il y a # minutes|dans # minutes;il y a # heure|dans # heure|il y a # heures|dans # heures;il y a # jour|dans # jour|il y a # jours|dans # jours;il y a # semaine|dans # semaine|il y a # semaines|dans # semaines;il y a # mois|dans # mois;il y a # trimestre|dans # trimestre|il y a # trimestres|dans # trimestres;il y a # an|dans # an|il y a # ans|dans # ans",
          "il y a #\u00a0s|dans #\u00a0s;il y a #\u00a0min|dans #\u00a0min;il y a #\u00a0h|dans #\u00a0h;il y a #\u00a0j|dans #\u00a0j;il y a # sem.|dans # sem.;il y a # m.|dans # m.;il y a # trim.|dans # trim.;il y a # a|dans # a",
          "-# s|+# s;-# min|+# min;-# h|+# h;-# j|+# j;-# sem.|+# sem.;-# m.|+# m.;-# trim.|+# trim.;-# a|+# a",
        ],
        "it": [
          "ora;questo minuto;quest’ora;oggi|ieri|domani|l’altro ieri|dopodomani;questa settimana|settimana scorsa|settimana prossima;questo mese|mese scorso|mese prossimo;questo trimestre|trimestre scorso|trimestre prossimo;quest’anno|anno scorso|anno prossimo~ora;questo minuto;quest’ora;oggi|ieri|domani|l’altro ieri|dopodomani;questa sett.|sett. scorsa|sett. prossima;questo mese|mese scorso|mese prossimo;questo trim.|trim. scorso|trim. prossimo;quest’anno|anno scorso|anno prossimo",
          "# secondo fa|tra # secondo|# secondi fa|tra # secondi;# minuto fa|tra # minuto|# minuti fa|tra # minuti;# ora fa|tra # ora|# ore fa|tra # ore;# giorno fa|tra # giorno|# giorni fa|tra # giorni;# settimana fa|tra # settimana|# settimane fa|tra # settimane;# mese fa|tra # mese|# mesi fa|tra # mesi;# trimestre fa|tra # trimestre|# trimestri fa|tra # trimestri;# anno fa|tra # anno|# anni fa|tra # anni",
          "# sec. fa|tra # sec.;# min fa|tra # min;# h fa|tra # h;# g fa|tra # g|# gg fa|tra # gg;# sett. fa|tra # sett.;# mese fa|tra # mese|# mesi fa|tra # mesi;# trim. fa|tra # trim.;# anno fa|tra # anno|# anni fa|tra # anni",
          "# s fa|tra # s;# min fa|tra # min;# h fa|tra # h;# g fa|tra # g|# gg fa|tra # gg;# sett. fa|tra # sett.;# mese fa|tra # mese|# mesi fa|tra # mesi;# trim. fa|tra # trim.;# anno fa|tra # anno|# anni fa|tra # anni",
        ],
        "pt": [
          "agora;este minuto;esta hora;hoje|ontem|amanhã|anteontem|depois de amanhã;esta semana|semana passada|próxima semana;este mês|mês passado|próximo mês;este trimestre|último trimestre|próximo trimestre;este ano|ano passado|próximo ano",
          "há # segundo|em # segundo|há # segundos|em # segundos;há # minuto|em # minuto|há # minutos|em # minutos;há # hora|em # hora|há # horas|em # horas;há # dia|em # dia|há # dias|em # dias;há # semana|em # semana|há # semanas|em # semanas;há # mês|em # mês|há # meses|em # meses;há # trimestre|em # trimestre|há # trimestres|em # trimestres;há # ano|em # ano|há # anos|em # anos",
          "há # seg.|em # seg.;há # min.|em # min.;há # h|em # h;há # dia|em # dia|há # dias|em # dias;há # sem.|em # sem.;há # mês|em # mês|há # meses|em # meses;há # trim.|em # trim.;há # ano|em # ano|há # anos|em # anos",
        ],
        "pt-PT": [
          "agora;este minuto;esta hora;hoje|ontem|amanhã|anteontem|depois de amanhã;esta semana|semana passada|próxima semana;este mês|mês passado|próximo mês;este trimestre|trimestre passado|próximo trimestre;este ano|ano passado|próximo ano~agora;este minuto;esta hora;hoje|ontem|amanhã|anteontem|depois de amanhã;esta semana|semana passada|próxima semana;este mês|mês passado|próximo mês;este trim.|trim. passado|próximo trim.;este ano|ano passado|próximo ano",
          "há # segundo|dentro de # segundo|há # segundos|dentro de # segundos;há # minuto|dentro de # minuto|há # minutos|dentro de # minutos;há # hora|dentro de # hora|há # horas|dentro de # horas;há # dia|dentro de # dia|há # dias|dentro de # dias;há # semana|dentro de # semana|há # semanas|dentro de # semanas;há # mês|dentro de # mês|há # meses|dentro de # meses;há # trimestre|dentro de # trimestre|há # trimestres|dentro de # trimestres;há # ano|dentro de # ano|há # anos|dentro de # anos",
          "há # s|dentro de # s;há # min|dentro de # min;há # h|dentro de # h;há # dia|dentro de # dia|há # dias|dentro de # dias;há # sem.|dentro de # sem.;há # mês|dentro de # mês|há # meses|dentro de # meses;há # trim.|dentro de # trim.;há # ano|dentro de # ano|há # anos|dentro de # anos",
          "-# s|+# s;-# min|+# min;-# h|+# h;-# dia|+# dia|-# dias|+# dias;-# sem.|+# sem.;-# mês|+# mês|-# meses|+# meses;-# trim.|+# trim.;-# ano|+# ano|-# anos|+# anos",
        ],
        "nl": [
          "nu;binnen een minuut;binnen een uur;vandaag|gisteren|morgen|eergisteren|overmorgen;deze week|vorige week|volgende week;deze maand|vorige maand|volgende maand;dit kwartaal|vorig kwartaal|volgend kwartaal;dit jaar|vorig jaar|volgend jaar",
          "# seconde geleden|over # seconde|# seconden geleden|over # seconden;# minuut geleden|over # minuut|# minuten geleden|over # minuten;# uur geleden|over # uur;# dag geleden|over # dag|# dagen geleden|over # dagen;# week geleden|over # week|# weken geleden|over # weken;# maand geleden|over # maand|# maanden geleden|over # maanden;# kwartaal geleden|over # kwartaal|# kwartalen geleden|over # kwartalen;# jaar geleden|over # jaar",
          "# sec. geleden|over # sec.;# min. geleden|over # min.;# uur geleden|over # uur;# dag geleden|over # dag|# dgn geleden|over # dgn;# week geleden|over # week|# weken geleden|over # weken;# maand geleden|over # maand|# maanden geleden|over # maanden;# kwart. geleden|over # kwart.;# jaar geleden|over # jaar",
          "# sec. geleden|over # sec.;# min. geleden|over # min.;# uur geleden|over # uur;# dag geleden|over # dag|# dgn geleden|over # dgn;# week geleden|over # week|# weken geleden|over # weken;# maand geleden|over # maand|# maanden geleden|over # maanden;# kw. geleden|over # kw.;# jaar geleden|over # jaar",
        ],
        "sv": [
          "nu;denna minut;denna timme;i dag|i går|i morgon|i förrgår|i övermorgon;denna vecka|förra veckan|nästa vecka;den här månaden|förra månaden|nästa månad;detta kvartal|förra kvartalet|nästa kvartal;i år|förra året|nästa år~nu;denna minut;denna timme;i dag|i går|i morgon|i förrgår|i övermorgon;denna v.|förra v.|nästa v.;denna mån.|förra mån.|nästa mån.;detta kv.|förra kv.|nästa kv.;i år|förra året|nästa år~nu;denna minut;denna timme;idag|igår|imorgon|i förrgår|i övermorgon;denna v.|förra v.|nästa v.;denna mån.|förra mån.|nästa mån.;detta kv.|förra kv.|nästa kv.;i år|förra året|nästa år",
          "för # sekund sedan|om # sekund|för # sekunder sedan|om # sekunder;för # minut sedan|om # minut|för # minuter sedan|om # minuter;för # timme sedan|om # timme|för # timmar sedan|om # timmar;för # dag sedan|om # dag|för # dagar sedan|om # dagar;för # vecka sedan|om # vecka|för # veckor sedan|om # veckor;för # månad sedan|om # månad|för # månader sedan|om # månader;för # kvartal sedan|om # kvartal;för # år sedan|om # år",
          "för # s sen|om\u00a0# sek|för # s sen|om # sek;för # min sen|om\u00a0# min;för # tim sedan|om # tim;för # d sedan|om # d|för\u00a0#\u00a0d sedan|om # d;för # v. sedan|om # v.;för # mån. sen|om # mån.;för # kv. sen|om # kv.;för # år sen|om # år",
          "−# s|+# s;−# min|+# min;−# h|+# h;−# d|+# d;−# v|+# v.;−# mån|+# mån.;−# kv|+# kv.;−# år|+# år",
        ],
        "ja": [
          "今;1 分以内;1 時間以内;今日|昨日|明日|一昨日|明後日;今週|先週|来週;今月|先月|来月;今四半期|前四半期|翌四半期;今年|昨年|来年",
          "# 秒前|# 秒後;# 分前|# 分後;# 時間前|# 時間後;# 日前|# 日後;# 週間前|# 週間後;# か月前|# か月後;# 四半期前|# 四半期後;# 年前|# 年後",
          null,
          "#秒前|#秒後;#分前|#分後;#時間前|#時間後;#日前|#日後;#週間前|#週間後;#か月前|#か月後;#四半期前|#四半期後;#年前|#年後",
        ],
        "ko": [
          "지금;현재 분;현재 시간;오늘|어제|내일|그저께|모레;이번 주|지난주|다음 주;이번 달|지난달|다음 달;이번 분기|지난 분기|다음 분기;올해|작년|내년",
          "#초 전|#초 후;#분 전|#분 후;#시간 전|#시간 후;#일 전|#일 후;#주 전|#주 후;#개월 전|#개월 후;#분기 전|#분기 후;#년 전|#년 후",
        ],
        "zh": [
          "现在;此刻;这一时间 / 此时;今天|昨天|明天|前天|后天;本周|上周|下周;本月|上个月|下个月;本季度|上季度|下季度;今年|去年|明年",
          "#秒钟前|#秒钟后;#分钟前|#分钟后;#小时前|#小时后;#天前|#天后;#周前|#周后;#个月前|#个月后;#个季度前|#个季度后;#年前|#年后",
          "#秒前|#秒后;#分钟前|#分钟后;#小时前|#小时后;#天前|#天后;#周前|#周后;#个月前|#个月后;#个季度前|#个季度后;#年前|#年后",
        ],
        "zh-TW": [
          "現在;這一分鐘;這一小時;今天|昨天|明天|前天|後天;本週|上週|下週;本月|上個月|下個月;這一季|上一季|下一季;今年|去年|明年",
          "# 秒前|# 秒後;# 分鐘前|# 分鐘後;# 小時前|# 小時後;# 天前|# 天後;# 週前|# 週後;# 個月前|# 個月後;# 季前|# 季後;# 年前|# 年後",
        ],
      };
      const relativeLocales = locales => resolveCanonicalLocales(locales)
        .filter(tag => !!relativeData[tag.split("-")[0]]);
      class RelativeTimeFormat {
        #number;
        #patterns;
        #auto;
        #plural;
        constructor(locales, options = {}) {
          this.locale = relativeLocales(locales)[0] || "en-US";
          this.#number = new ResolvedNumberFormat(this.locale);
          const language = this.locale.split("-")[0];
          const isZhTrad = /^zh-(?:Hant|(?:[A-Z][a-z]{3}-)?(?:TW|HK|MO))(?:-|$)/.test(this.locale);
          const isPtPt = /^pt-(?:[A-Z][a-z]{3}-)?(?!BR)[A-Z]{2}(?:-|$)/.test(this.locale);
          const data = (isZhTrad && relativeData["zh-TW"])
            || (isPtPt && relativeData["pt-PT"])
            || relativeData[this.locale] || relativeData[language];
          this.#plural = language === "fr" || (language === "pt" && !isPtPt);
          const style = options.style, numeric = options.numeric;
          this.style = style === undefined ? "long" : NativeString(style);
          this.numeric = numeric === undefined ? "always" : NativeString(numeric);
          if (!["long","short","narrow"].includes(this.style) ||
              !["auto","always"].includes(this.numeric)) throw new RangeError("Invalid relative time option");
          const short = data[2] || data[1];
          this.#patterns = (this.style === "long" ? data[1]
            : this.style === "short" ? short : data[3] || short).split(";");
          if (this.numeric === "auto") {
            // Short and narrow forms can abbreviate calendar words as well.
            const [long, brief = long, narrow = brief] = data[0].split("~");
            this.#auto = (this.style === "long" ? long : this.style === "short" ? brief : narrow).split(";");
          }
        }
        format(value, unit) {
          return this.formatToParts(value, unit).map(part => part.value).join("");
        }
        formatToParts(value, unit) {
          const number = +value, name = NativeString(unit).replace(/s$/, "");
          const i = relativeUnits.indexOf(name);
          if (i < 0) throw new RangeError("Invalid unit");
          if (!nativeIsFinite(number)) throw new RangeError("Invalid value");
          const magnitude = mathAbs(number), past = number < 0 || objectIs(number, -0);
          if (this.#auto && nativeIsInteger(number) && magnitude <= 2) {
            const automatic = this.#auto[i].split("|")[magnitude * 2 - NativeNumber(number < 0)];
            if (automatic) return [{type:"literal", value:automatic}];
          }
          const choices = this.#patterns[i].split("|");
          const one = this.#plural ? magnitude < 2 : magnitude === 1;
          const pattern = choices[(one || choices.length === 2 ? 0 : 2) + (past ? 0 : 1)];
          const [before, after] = pattern.split("#");
          const parts = this.#number.formatToParts(magnitude);
          for (const part of parts) part.unit = name;
          if (before) parts.unshift({type:"literal",value:before});
          if (after) parts.push({type:"literal",value:after});
          return parts;
        }
        resolvedOptions() {
          return {
            locale: this.locale,
            style: this.style,
            numeric: this.numeric,
            numberingSystem: "latn",
          };
        }
        static supportedLocalesOf(locales) {
          return relativeLocales(locales);
        }
      }
      Intl.RelativeTimeFormat = RelativeTimeFormat;
    }
    if (typeof Intl.ListFormat !== "function") {
      class ListFormat {
        constructor(locales, options = {}) {
          this.locale = localeOf(locales);
          this.type = ["conjunction", "disjunction", "unit"].includes(
            options.type,
          )
            ? options.type
            : "conjunction";
          this.style = ["long", "short", "narrow"].includes(options.style)
            ? options.style
            : "long";
        }
        _items(values) {
          const items = [];
          for (const value of values) {
            if (typeof value !== "string")
              throw new TypeError("List items must be strings");
            if (items.length >= 4096)
              throw new RangeError("List item limit exceeded");
            items.push(value);
          }
          return items;
        }
        _separator(final = false) {
          if (this.type === "unit")
            return this.style === "long"
              ? ", "
              : this.style === "short"
                ? ", "
                : " ";
          if (this.type === "disjunction") return final ? " or " : ", ";
          return final ? " and " : ", ";
        }
        format(values) {
          const items = this._items(values);
          if (items.length < 2) return items[0] || "";
          if (items.length === 2)
            return items[0] + this._separator(true) + items[1];
          return (
            items.slice(0, -1).join(this._separator(false)) +
            "," +
            this._separator(true) +
            items[items.length - 1]
          );
        }
        formatToParts(values) {
          const items = this._items(values),
            parts = [];
          for (let at = 0; at < items.length; at++) {
            if (at)
              parts.push({
                type: "literal",
                value:
                  items.length === 2
                    ? this._separator(true)
                    : at === items.length - 1
                      ? "," + this._separator(true)
                      : this._separator(false),
              });
            parts.push({ type: "element", value: items[at] });
          }
          return parts;
        }
        resolvedOptions() {
          return { locale: this.locale, type: this.type, style: this.style };
        }
        static supportedLocalesOf(locales) {
          return supportedLocales(locales);
        }
      }
      Intl.ListFormat = ListFormat;
    }
    if (typeof Intl.DisplayNames !== "function") {
      const languages = {
          __proto__: null,
          en: "English",
          es: "Spanish",
          fr: "French",
          de: "German",
          it: "Italian",
          ja: "Japanese",
          ko: "Korean",
          pt: "Portuguese",
          ru: "Russian",
          zh: "Chinese",
          ar: "Arabic",
          hi: "Hindi",
        },
        regions = {
          __proto__: null,
          US: "United States",
          GB: "United Kingdom",
          CA: "Canada",
          DE: "Germany",
          FR: "France",
          JP: "Japan",
          CN: "China",
          IN: "India",
        },
        currencies = {
          __proto__: null,
          USD: "US Dollar",
          EUR: "Euro",
          GBP: "British Pound",
          JPY: "Japanese Yen",
        },
        dateTimeFields = {
          __proto__: null,
          year: "year",
          month: "month",
          week: "week",
          day: "day",
          hour: "hour",
          minute: "minute",
          second: "second",
        };
      class DisplayNames {
        constructor(locales, options = {}) {
          if (!options || !options.type)
            throw new TypeError("type is required");
          this.locale = localeOf(locales);
          this.type = String(options.type);
          this.style = ["long", "short", "narrow"].includes(options.style)
            ? options.style
            : "long";
          this.fallback = options.fallback === "none" ? "none" : "code";
          this.languageDisplay =
            options.languageDisplay === "dialect" ? "dialect" : "standard";
        }
        of(code) {
          code = String(code);
          let value;
          if (this.type === "language")
            value = languages[code.toLowerCase().split("-")[0]];
          else if (this.type === "region") value = regions[code.toUpperCase()];
          else if (this.type === "currency")
            value = currencies[code.toUpperCase()];
          else if (this.type === "dateTimeField")
            value = dateTimeFields[code];
          else if (this.type === "script" || this.type === "calendar")
            value = undefined;
          else throw new RangeError("Invalid type");
          return value === undefined
            ? this.fallback === "none"
              ? undefined
              : code
            : value;
        }
        resolvedOptions() {
          return {
            locale: this.locale,
            style: this.style,
            type: this.type,
            fallback: this.fallback,
            languageDisplay: this.languageDisplay,
          };
        }
        static supportedLocalesOf(locales) {
          return supportedLocales(locales);
        }
      }
      Intl.DisplayNames = DisplayNames;
    }
  }
  if (typeof globalThis.Intl.Segmenter !== "function") {
    /* Walk UTF-16 boundaries without keeping an array of every segment.
       The fallback handles common Unicode clusters and word joins; it
       doesn't carry a dictionary for language-specific word breaking. */
    const hangul = n => n >= 0xac00 && n <= 0xd7a3 ? (n - 0xac00) % 28 ? 3 : 2
      : (n >= 0x1100 && n <= 0x115f) || (n >= 0xa960 && n <= 0xa97c) ? 1
      : (n >= 0x1160 && n <= 0x11a7) || (n >= 0xd7b0 && n <= 0xd7c6) ? 4
      : (n >= 0x11a8 && n <= 0x11ff) || (n >= 0xd7cb && n <= 0xd7fb) ? 5 : 0;
    const flag = n => n >= 0x1f1e6 && n <= 0x1f1ff;
    // A missing binary Unicode property must not disable the entire Intl module.
    let pictographs;
    const pictograph = c => {
      if (!pictographs) {
        try {
          const Pattern = globalThis.__tilefinchWorkerCloneIntrinsics?.owner?.RegExp || NativeRegExp;
          pictographs = new Pattern("\\p{Extended_Pictographic}", "u");
        } catch (_) {
          pictographs = /[\u2600-\u27bf\u{1f300}-\u{1faff}]/u;
        }
      }
      return pictographs.test(c);
    };
    const control = c => /[\p{Cc}\p{Zl}\p{Zp}]/u.test(c);
    function* clusters(text) {
      let start = 0, at = 0, prior = "", h = 0, odd = false,
          emoji = false, join = false, virama = false;
      for (const c of text) {
        const n = c.codePointAt(0);
        if (n < 128 && !virama) {
          if (at && !(prior === "\r" && c === "\n")) {
            yield text.slice(start, at);
            start = at;
          }
          odd = emoji = join = false;
          h = 0;
          prior = c;
          at++;
          continue;
        }
        const next = hangul(n);
        const extend = /[\p{M}\u200c]/u.test(c) || (n >= 0x1f3fb && n <= 0x1f3ff) ||
          (n >= 0xe0020 && n <= 0xe007f);
        const keep = prior === "\r" && c === "\n" ||
          (!control(c) && !control(prior) && (
            extend || c === "\u200d" || (join && pictograph(c)) ||
            (virama && /\p{L}/u.test(c)) || (odd && flag(n)) ||
            (h === 1 && next >= 1 && next <= 4) ||
            ((h === 2 || h === 4) && (next === 4 || next === 5)) ||
            ((h === 3 || h === 5) && next === 5)));
        if (at && !keep) {
          yield text.slice(start, at);
          start = at;
          odd = emoji = virama = false;
        }
        join = c === "\u200d" && emoji;
        if (!extend) emoji = pictograph(c);
        if (/[\u094d\u09cd\u0acd\u0b4d\u0c4d\u0d4d]/u.test(c)) virama = true;
        else if (!extend && c !== "\u200d") virama = false;
        odd = flag(n) && !odd;
        prior = c;
        h = next;
        at += c.length;
      }
      if (at) yield text.slice(start);
    }
    // Distinguish scripts without allocating a boundary map or a dictionary.
    // A prolonged sound mark belongs to the kana run, not the next word.
    const reKatakana = /^[\p{Script=Katakana}ーｰ]/u,
      reHan = /^\p{Script=Han}/u,
      reHiragana = /^\p{Script=Hiragana}/u,
      reWord = /^[\p{L}\p{N}\p{Pc}]/u,
      reSpace = /^\p{Zs}/u;
    const wordKind = c => {
      const n = c.charCodeAt(0);
      if (n < 128) {
        return (n >= 65 && n <= 90) || (n >= 97 && n <= 122)
          || (n >= 48 && n <= 57) || n === 95 ? 1 : 0;
      }
      return reKatakana.test(c) ? 2
        : reHan.test(c) ? 3 : reHiragana.test(c) ? 4
        : reWord.test(c) ? 1 : 0;
    };
    function* words(text) {
      const pieces = clusters(text);
      let next = pieces.next(), start = 0;
      while (!next.done) {
        const first = next.value, kind = wordKind(first);
        let end = start + first.length, last = first;
        next = pieces.next();
        if (first === " " || reSpace.test(first)) {
          while (!next.done && (next.value === " " || reSpace.test(next.value))) {
            end += next.value.length;
            next = pieces.next();
          }
        } else if (kind === 1 || kind === 2) {
          while (!next.done) {
            const c = next.value;
            if (wordKind(c) !== kind) {
              if (kind === 2) break;
              const after = text.slice(end + c.length, end + c.length + 2);
              const hebrew = /^\p{Script=Hebrew}/u.test(last);
              if (hebrew && /^[׳']$/u.test(c) && !/^\p{L}/u.test(after)) {
                end += c.length;
                next = pieces.next();
                break;
              }
              if (wordKind(after) !== 1 ||
                  !((/^[.'’:·׳]$/u.test(c) && /^\p{L}/u.test(last) && /^\p{L}/u.test(after)) ||
                    (hebrew && /^[״"]$/u.test(c) && /^\p{Script=Hebrew}/u.test(after)) ||
                    (/^[.,'’\u202f\u066b\u066c]$/u.test(c) && /^\p{N}/u.test(last) && /^\p{N}/u.test(after)))) break;
            }
            end += c.length;
            last = c;
            next = pieces.next();
          }
        }
        const segment = text.slice(start, end);
        yield {segment, index:start, input:text, isWordLike:!!kind && /[\p{L}\p{N}]/u.test(segment)};
        start = end;
      }
    }
    class TilefinchSegmenter {
      constructor(locales, options = {}) {
        this.locale = TilefinchSegmenter.supportedLocalesOf(locales)[0] || "en-US";
        const granularity = options.granularity;
        this.granularity = granularity === undefined ? "grapheme" : String(granularity);
        if (!["grapheme", "word", "sentence"].includes(this.granularity))
          throw new RangeError("Invalid granularity");
      }
      segment(input) {
        const text = String(input), kind = this.granularity;
        function* segments() {
          if (kind === "word") yield* words(text);
          else if (kind === "grapheme") {
            let index = 0;
            for (const segment of clusters(text)) {
              yield {segment, index, input:text};
              index += segment.length;
            }
          } else {
            const pattern = /[^.!?。！？\n]*(?:[.!?。！？\n]+\s*|$)/g;
            let match;
            while ((match = pattern.exec(text)) !== null && match[0] !== "")
              yield {segment:match[0], index:match.index, input:text};
          }
        }
        return {
          [Symbol.iterator]:segments,
          containing(at) {
            at = mathTrunc(+at || 0);
            if (at < 0 || at >= text.length) return undefined;
            for (const entry of segments())
              if (at < entry.index + entry.segment.length) return entry;
          },
        };
      }
      resolvedOptions() {
        return { locale: this.locale, granularity: this.granularity };
      }
      static supportedLocalesOf(locales) {
        return ResolvedNumberFormat.supportedLocalesOf(locales);
      }
    }
    globalThis.Intl.Segmenter = TilefinchSegmenter;
  }
});
