.pragma library

// A curve ({time, value, inTangent, outTangent, interp} keys, by time) and a
// gradient ({position, color} stops, by position) as the engine reads them.
// An edit shows before the engine has it, so the fields work them out
// themselves; the answers are PhAnimationChannel's and PhGradient's.

function autoSlope(keys, i) {
    var slope = function(from, to) {
        var dt = keys[to].time - keys[from].time
        return dt > 0 ? (keys[to].value - keys[from].value) / dt : 0
    }
    var last = keys.length - 1
    if (last <= 0) return 0
    if (i === 0) return slope(0, 1)
    if (i === last) return slope(last - 1, last)
    var before = slope(i - 1, i), after = slope(i, i + 1)
    if (before * after <= 0) return 0
    var most = 3 * Math.min(Math.abs(before), Math.abs(after))
    return Math.max(-most, Math.min(most, slope(i - 1, i + 1)))
}

function evaluate(keys, time) {
    var n = keys.length
    if (n === 0) return 0
    if (n === 1 || time <= keys[0].time) return keys[0].value
    if (time >= keys[n - 1].time) return keys[n - 1].value
    var i = 0
    while (i + 1 < n && keys[i + 1].time <= time) ++i
    var a = keys[i], b = keys[i + 1]
    var dt = b.time - a.time
    if (dt <= 0) return b.value
    var u = (time - a.time) / dt
    if (a.interp === "Constant") return a.value
    if (a.interp === "Linear") return a.value + (b.value - a.value) * u
    var bezier = a.interp === "Bezier"
    var m0 = bezier ? a.outTangent : autoSlope(keys, i)
    var m1 = bezier ? b.inTangent : autoSlope(keys, i + 1)
    var u2 = u * u, u3 = u2 * u
    return (2 * u3 - 3 * u2 + 1) * a.value + (u3 - 2 * u2 + u) * m0 * dt
         + (3 * u2 - 2 * u3) * b.value + (u3 - u2) * m1 * dt
}

function color(stops, position) {
    var n = stops.length
    if (n === 0) return { r: 1, g: 1, b: 1, a: 1 }
    if (position < stops[0].position) return stops[0].color
    for (var i = 1; i < n; ++i) {
        if (position >= stops[i].position) continue
        var a = stops[i - 1], b = stops[i]
        var u = (position - a.position) / (b.position - a.position)
        var mix = function(key) { return a.color[key] + (b.color[key] - a.color[key]) * u }
        return { r: mix("r"), g: mix("g"), b: mix("b"), a: mix("a") }
    }
    return stops[n - 1].color
}

function css(c) {
    var byte = function(v) { return Math.round(Math.max(0, Math.min(1, v)) * 255) }
    return "rgba(" + byte(c.r) + "," + byte(c.g) + "," + byte(c.b) + ","
         + Math.max(0, Math.min(1, c.a)) + ")"
}

// `items` with the one at `index` replaced by `item`, back in the order of
// `key`, and where it went: {items, index}. The order is the engine's own:
// equal ones stay as they were.
function moved(items, index, item, key) {
    var tagged = items.map(function(each, i) {
        return { item: i === index ? item : each, i: i } })
    if (index === items.length) tagged.push({ item: item, i: index })
    tagged.sort(function(a, b) { return a.item[key] - b.item[key] || a.i - b.i })
    return { items: tagged.map(function(each) { return each.item }),
             index: tagged.findIndex(function(each) { return each.i === index }) }
}
