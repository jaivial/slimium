/* slimium-native dom.js: a small Intl (QuickJS-ng ships none). English-style output for every
 * locale; enough for apps that format clocks, numbers and plurals during boot. */
'use strict';
(function () {
const G = globalThis;
if (G.Intl) return;
const pad = (n, w) => String(n).padStart(w || 2, '0');
const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
const DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
const canon = l => { if (Array.isArray(l)) l = l[0]; if (l instanceof Locale) l = l.baseName; l = l === undefined || l === null ? 'en-US' : String(l); return l.replace('_', '-') || 'en-US'; };
let TZ = null;
const tz = () => TZ || (TZ = (G.__ne_core.NE.pageInfo().tz || 'UTC'));
class Locale {
  constructor(tag, o) { const t = canon(tag).split('-'); this.language = t[0].toLowerCase(); this.script = t.find(x => /^[A-Z][a-z]{3}$/.test(x)); this.region = (t.find((x, i) => i > 0 && /^([A-Za-z]{2}|\d{3})$/.test(x)) || (o && o.region) || undefined); if (this.region) this.region = this.region.toUpperCase(); this.baseName = [this.language, this.script, this.region].filter(Boolean).join('-'); this.calendar = 'gregory'; this.numberingSystem = 'latn'; this.hourCycle = 'h12'; }
  maximize() { return new Locale(this.region ? this.baseName : this.language + '-' + (this.language === 'en' ? 'US' : this.language.toUpperCase())); }
  minimize() { return new Locale(this.language); }
  toString() { return this.baseName; }
  getWeekInfo() { return {firstDay: 7, weekend: [6, 7], minimalDays: 1}; }
  get weekInfo() { return this.getWeekInfo(); }
  getTextInfo() { return {direction: /^(ar|he|fa|ur)$/.test(this.language) ? 'rtl' : 'ltr'}; }
  get textInfo() { return this.getTextInfo(); }
  getHourCycles() { return ['h12']; } getCalendars() { return ['gregory']; } getTimeZones() { return [tz()]; }
}
function dtParts(d, o) {
  const p = [];
  const add = (type, value) => { if (p.length && type !== 'literal' && p[p.length - 1].type !== 'literal') p.push({type: 'literal', value: ' '}); p.push({type, value: String(value)}); };
  const lit = v => p.push({type: 'literal', value: v});
  const utc = (o.timeZone === 'UTC' || o.timeZone === 'Etc/UTC') && tz() !== o.timeZone;
  const Y = utc ? d.getUTCFullYear() : d.getFullYear(), M = utc ? d.getUTCMonth() : d.getMonth(), D = utc ? d.getUTCDate() : d.getDate();
  const h = utc ? d.getUTCHours() : d.getHours(), mi = utc ? d.getUTCMinutes() : d.getMinutes(), s = utc ? d.getUTCSeconds() : d.getSeconds(), wd = utc ? d.getUTCDay() : d.getDay();
  let any = o.weekday || o.year || o.month || o.day || o.hour || o.minute || o.second || o.dateStyle || o.timeStyle;
  if (!any) o = Object.assign({}, o, {year: 'numeric', month: 'numeric', day: 'numeric'});
  if (o.dateStyle) { const ds = o.dateStyle; o = Object.assign({}, o, ds === 'full' ? {weekday: 'long', year: 'numeric', month: 'long', day: 'numeric'} : ds === 'long' ? {year: 'numeric', month: 'long', day: 'numeric'} : ds === 'medium' ? {year: 'numeric', month: 'short', day: 'numeric'} : {year: '2-digit', month: 'numeric', day: 'numeric'}); }
  if (o.timeStyle) o = Object.assign({}, o, {hour: 'numeric', minute: '2-digit'}, o.timeStyle === 'short' ? {} : {second: '2-digit'});
  if (o.weekday) { add('weekday', o.weekday === 'long' ? DAYS[wd] : o.weekday === 'short' ? DAYS[wd].slice(0, 3) : DAYS[wd][0]); if (o.month || o.day || o.year) lit(', '); }
  if (o.month && /^(long|short|narrow)$/.test(o.month)) {
    p.push({type: 'month', value: o.month === 'long' ? MONTHS[M] : o.month === 'short' ? MONTHS[M].slice(0, 3) : MONTHS[M][0]});
    if (o.day) { lit(' '); p.push({type: 'day', value: o.day === '2-digit' ? pad(D) : String(D)}); }
    if (o.year) { lit(o.day ? ', ' : ' '); p.push({type: 'year', value: o.year === '2-digit' ? pad(Y % 100) : String(Y)}); }
  } else if (o.month || o.day || o.year) {
    const seg = [];
    if (o.month) seg.push({type: 'month', value: o.month === '2-digit' ? pad(M + 1) : String(M + 1)});
    if (o.day) seg.push({type: 'day', value: o.day === '2-digit' ? pad(D) : String(D)});
    if (o.year) seg.push({type: 'year', value: o.year === '2-digit' ? pad(Y % 100) : String(Y)});
    seg.forEach((x, i) => { if (i) lit('/'); p.push(x); });
  }
  if (o.hour || o.minute || o.second) {
    if (p.length) lit(', ');
    const h12 = o.hour12 !== undefined ? o.hour12 : o.hourCycle ? /h1[12]/.test(o.hourCycle) : true;
    const hh = h12 ? (h % 12 || 12) : h;
    if (o.hour) p.push({type: 'hour', value: o.hour === '2-digit' || !h12 ? pad(hh) : String(hh)});
    if (o.minute) { if (o.hour) lit(':'); p.push({type: 'minute', value: pad(mi)}); }
    if (o.second) { lit(':'); p.push({type: 'second', value: pad(s)}); }
    if (o.hour && h12) { lit(' '); p.push({type: 'dayPeriod', value: h < 12 ? 'AM' : 'PM'}); }
  }
  if (o.timeZoneName) { lit(' '); p.push({type: 'timeZoneName', value: utc ? 'UTC' : 'GMT'}); }
  return p;
}
class DateTimeFormat {
  constructor(loc, o) { this._l = canon(loc); this._o = Object.assign({}, o || {}); if (!this._o.timeZone) this._o.timeZone = tz(); }
  format(d) { return this.formatToParts(d).map(x => x.value).join(''); }
  formatToParts(d) { d = d === undefined ? new Date() : new Date(typeof d === 'number' ? d : +d); if (isNaN(d)) throw new RangeError('Invalid time value'); return dtParts(d, this._o); }
  formatRange(a, b) { return this.format(a) + ' – ' + this.format(b); }
  formatRangeToParts(a, b) { return [...this.formatToParts(a), {type: 'literal', value: ' – ', source: 'shared'}, ...this.formatToParts(b)]; }
  resolvedOptions() { return Object.assign({locale: this._l, calendar: 'gregory', numberingSystem: 'latn', timeZone: this._o.timeZone, hourCycle: 'h12', hour12: true}, this._o); }
  static supportedLocalesOf(l) { return [].concat(l || []).map(canon); }
}
Object.defineProperty(DateTimeFormat.prototype, 'format', {get() { const f = d => this.formatToParts(d).map(x => x.value).join(''); return f; }, configurable: true});
function group(s) { return s.replace(/\B(?=(\d{3})+(?!\d))/g, ','); }
class NumberFormat {
  constructor(loc, o) { this._l = canon(loc); this._o = Object.assign({}, o || {}); }
  formatToParts(n) {
    const o = this._o;
    let x = typeof n === 'bigint' ? Number(n) : +n;
    if (isNaN(x)) return [{type: 'nan', value: 'NaN'}];
    const parts = [];
    if (x < 0 || Object.is(x, -0)) { parts.push({type: 'minusSign', value: '-'}); x = -x; }
    else if (o.signDisplay === 'always' || (o.signDisplay === 'exceptZero' && x)) parts.push({type: 'plusSign', value: '+'});
    if (!isFinite(x)) { parts.push({type: 'infinity', value: '∞'}); return parts; }
    let suffix = '';
    if (o.style === 'percent') { x *= 100; suffix = '%'; }
    if (o.notation === 'compact') { for (const [lim, s] of [[1e12, 'T'], [1e9, 'B'], [1e6, 'M'], [1e3, 'K']]) if (x >= lim) { x /= lim; suffix = s + suffix; break; } }
    const minF = o.minimumFractionDigits !== undefined ? o.minimumFractionDigits : o.style === 'currency' ? 2 : 0;
    const maxF = Math.max(minF, o.maximumFractionDigits !== undefined ? o.maximumFractionDigits : o.style === 'currency' ? 2 : o.style === 'percent' || o.notation === 'compact' ? (o.notation === 'compact' && x < 100 ? 1 : 0) : 3);
    let s = o.maximumSignificantDigits ? String(+x.toPrecision(o.maximumSignificantDigits)) : x.toFixed(maxF);
    if (s.includes('.')) { s = s.replace(/0+$/, ''); const fl = s.split('.')[1].length; if (fl < minF) s += '0'.repeat(minF - fl); if (s.endsWith('.')) s = s.slice(0, -1); }
    else if (minF) s += '.' + '0'.repeat(minF);
    let [ip, fp] = s.split('.');
    if (o.minimumIntegerDigits) ip = ip.padStart(o.minimumIntegerDigits, '0');
    if (o.style === 'currency') parts.push({type: 'currency', value: ({USD: '$', EUR: '€', GBP: '£', JPY: '¥', INR: '₹', BRL: 'R$'})[o.currency] || (o.currency || '') + ' '});
    const g = o.useGrouping === false ? ip : group(ip);
    g.split(',').forEach((x, i) => { if (i) parts.push({type: 'group', value: ','}); parts.push({type: 'integer', value: x}); });
    if (fp !== undefined) { parts.push({type: 'decimal', value: '.'}); parts.push({type: 'fraction', value: fp}); }
    if (suffix) parts.push({type: suffix === '%' ? 'percentSign' : 'compact', value: suffix});
    if (o.style === 'unit' && o.unit) parts.push({type: 'literal', value: ' '}, {type: 'unit', value: o.unit});
    return parts;
  }
  format(n) { return this.formatToParts(n).map(x => x.value).join(''); }
  formatRange(a, b) { return this.format(a) + '–' + this.format(b); }
  resolvedOptions() { return Object.assign({locale: this._l, numberingSystem: 'latn', style: 'decimal', minimumIntegerDigits: 1, minimumFractionDigits: 0, maximumFractionDigits: 3, useGrouping: 'auto', notation: 'standard', signDisplay: 'auto', roundingMode: 'halfExpand'}, this._o); }
  static supportedLocalesOf(l) { return [].concat(l || []).map(canon); }
}
Object.defineProperty(NumberFormat.prototype, 'format', {get() { return n => this.formatToParts(n).map(x => x.value).join(''); }, configurable: true});
class Collator {
  constructor(loc, o) { this._l = canon(loc); this._o = o || {}; }
  compare(a, b) { a = String(a); b = String(b); if (this._o.sensitivity === 'base' || this._o.sensitivity === 'accent') { a = a.toLowerCase(); b = b.toLowerCase(); } if (this._o.numeric) { const r = /(\d+)|(\D+)/g; const x = a.match(r) || [], y = b.match(r) || []; for (let i = 0; i < Math.min(x.length, y.length); i++) { const p = x[i], q = y[i]; if (/^\d/.test(p) && /^\d/.test(q)) { if (+p !== +q) return +p < +q ? -1 : 1; } else if (p !== q) return p.localeCompare(q); } return x.length - y.length; } return a < b ? -1 : a > b ? 1 : 0; }
  resolvedOptions() { return Object.assign({locale: this._l, usage: 'sort', sensitivity: 'variant', ignorePunctuation: false, collation: 'default', numeric: false, caseFirst: 'false'}, this._o); }
  static supportedLocalesOf(l) { return [].concat(l || []).map(canon); }
}
Object.defineProperty(Collator.prototype, 'compare', {get() { const c = Collator.prototype.cmp || null; void c; return (a, b) => Collator.prototype._cmp.call(this, a, b); }, configurable: true});
Collator.prototype._cmp = function (a, b) {
  a = String(a); b = String(b);
  const o = this._o;
  if (o.sensitivity === 'base' || o.sensitivity === 'accent') { a = a.toLowerCase(); b = b.toLowerCase(); }
  if (o.numeric) { const r = /(\d+)|(\D+)/g; const x = a.match(r) || [], y = b.match(r) || []; for (let i = 0; i < Math.min(x.length, y.length); i++) { const p = x[i], q = y[i]; if (/^\d/.test(p) && /^\d/.test(q)) { if (+p !== +q) return +p < +q ? -1 : 1; } else if (p !== q) return p < q ? -1 : 1; } return x.length - y.length; }
  const la = a.toLowerCase(), lb = b.toLowerCase();
  if (la !== lb) return la < lb ? -1 : 1;
  return a < b ? 1 : a > b ? -1 : 0;
};
class PluralRules {
  constructor(loc, o) { this._l = canon(loc); this._o = o || {}; }
  select(n) { n = +n; if (this._o.type === 'ordinal') { const a = n % 10, b = n % 100; return a === 1 && b !== 11 ? 'one' : a === 2 && b !== 12 ? 'two' : a === 3 && b !== 13 ? 'few' : 'other'; } return n === 1 ? 'one' : 'other'; }
  selectRange(a, b) { return this.select(b); }
  resolvedOptions() { return {locale: this._l, type: this._o.type || 'cardinal', pluralCategories: this._o.type === 'ordinal' ? ['few', 'one', 'two', 'other'] : ['one', 'other'], minimumIntegerDigits: 1, minimumFractionDigits: 0, maximumFractionDigits: 3}; }
  static supportedLocalesOf(l) { return [].concat(l || []).map(canon); }
}
class RelativeTimeFormat {
  constructor(loc, o) { this._l = canon(loc); this._o = o || {}; }
  format(v, unit) {
    unit = String(unit).replace(/s$/, ''); v = +v;
    if (this._o.numeric === 'auto') { if (unit === 'day' && v === 0) return 'today'; if (unit === 'day' && v === 1) return 'tomorrow'; if (unit === 'day' && v === -1) return 'yesterday'; if (v === 0) return 'this ' + unit; if (v === 1) return 'next ' + unit; if (v === -1) return 'last ' + unit; }
    const a = Math.abs(v), u = a === 1 ? unit : unit + 's';
    return v < 0 || Object.is(v, -0) ? a + ' ' + u + ' ago' : 'in ' + a + ' ' + u;
  }
  formatToParts(v, u) { return [{type: 'literal', value: this.format(v, u)}]; }
  resolvedOptions() { return {locale: this._l, style: this._o.style || 'long', numeric: this._o.numeric || 'always', numberingSystem: 'latn'}; }
  static supportedLocalesOf(l) { return [].concat(l || []).map(canon); }
}
class ListFormat {
  constructor(loc, o) { this._l = canon(loc); this._o = o || {}; }
  format(list) { const a = [...list].map(String); const w = this._o.type === 'disjunction' ? 'or' : this._o.type === 'unit' ? '' : 'and'; if (a.length < 2) return a.join(''); if (a.length === 2) return w ? a[0] + ' ' + w + ' ' + a[1] : a.join(', '); return a.slice(0, -1).join(', ') + (w ? ', ' + w + ' ' : ', ') + a[a.length - 1]; }
  formatToParts(list) { return [{type: 'literal', value: this.format(list)}]; }
  resolvedOptions() { return {locale: this._l, type: this._o.type || 'conjunction', style: this._o.style || 'long'}; }
}
class Segmenter {
  constructor(loc, o) { this._l = canon(loc); this._g = (o && o.granularity) || 'grapheme'; }
  segment(str) {
    str = String(str);
    const segs = [];
    if (this._g === 'word') { const re = /\w+|[^\w]/gu; let m; while ((m = re.exec(str))) segs.push({segment: m[0], index: m.index, input: str, isWordLike: /\w/.test(m[0])}); }
    else if (this._g === 'sentence') { const re = /[^.!?]+[.!?]*\s*/g; let m; while ((m = re.exec(str))) segs.push({segment: m[0], index: m.index, input: str}); }
    else { let i = 0; for (const ch of str) { segs.push({segment: ch, index: i, input: str}); i += ch.length; } }
    const r = {[Symbol.iterator]() { return segs[Symbol.iterator](); }, containing(i) { return segs.find(s => i >= s.index && i < s.index + s.segment.length); }};
    return r;
  }
  resolvedOptions() { return {locale: this._l, granularity: this._g}; }
}
class DisplayNames {
  constructor(loc, o) { this._l = canon(loc); this._o = o || {}; }
  of(code) { const n = {en: 'English', es: 'Spanish', pt: 'Portuguese', fr: 'French', de: 'German', it: 'Italian', US: 'United States', ES: 'Spain', GB: 'United Kingdom', BR: 'Brazil', MX: 'Mexico', IN: 'India'}; return n[code] || code; }
  resolvedOptions() { return Object.assign({locale: this._l, style: 'long', fallback: 'code'}, this._o); }
}
/* DateTimeFormat, NumberFormat and Collator may be called without new */
const callable = K => { const F = function (l, o) { return new K(l, o); }; Object.defineProperty(F, 'name', {value: K.name}); F.prototype = K.prototype; K.prototype.constructor = F; F.supportedLocalesOf = K.supportedLocalesOf; return F; };
const Intl = {DateTimeFormat: callable(DateTimeFormat), NumberFormat: callable(NumberFormat), Collator: callable(Collator), PluralRules, RelativeTimeFormat, ListFormat, Segmenter, DisplayNames, Locale,
  getCanonicalLocales(l) { return [].concat(l || []).map(canon); }, supportedValuesOf(k) { return k === 'timeZone' ? [tz()] : k === 'currency' ? ['EUR', 'USD'] : []; }};
for (const k of Object.keys(Intl)) if (typeof Intl[k] === 'function' && !Intl[k].supportedLocalesOf) Intl[k].supportedLocalesOf = l => [].concat(l || []).map(canon);
Object.defineProperty(G, 'Intl', {value: Intl, writable: true, configurable: true});
const dtf = (o) => new DateTimeFormat('en-US', o);
Date.prototype.toLocaleDateString = function (l, o) { return dtf(Object.assign({year: 'numeric', month: 'numeric', day: 'numeric'}, o)).format(this); };
Date.prototype.toLocaleTimeString = function (l, o) { return dtf(Object.assign({hour: 'numeric', minute: '2-digit', second: '2-digit'}, o)).format(this); };
Date.prototype.toLocaleString = function (l, o) { return o ? dtf(o).format(this) : dtf({year: 'numeric', month: 'numeric', day: 'numeric', hour: 'numeric', minute: '2-digit', second: '2-digit'}).format(this); };
Number.prototype.toLocaleString = function (l, o) { return new NumberFormat(l, o).format(this.valueOf()); };
String.prototype.localeCompare = (function (orig) { return function (b, l, o) { return o ? new Collator(l, o)._cmp(String(this), b) : orig.call(this, b); }; })(String.prototype.localeCompare);
})();
