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

// PhTween::ease's, each as it eases in.
var easeIns = {
    Quad: function(t) { return t * t },
    Cubic: function(t) { return t * t * t },
    Quart: function(t) { return Math.pow(t, 4) },
    Quint: function(t) { return Math.pow(t, 5) },
    Sine: function(t) { return 1 - Math.cos(t * Math.PI / 2) },
    Expo: function(t) { return (Math.pow(2, 10 * (t - 1)) - 1 / 1024) / (1 - 1 / 1024) },
    Circ: function(t) { return 1 - Math.sqrt(1 - t * t) },
    Back: function(t) { return t * t * (2.70158 * t - 1.70158) },
    Elastic: function(t) {
        return -easeIns.Expo(t) * Math.sin((t - 1.075) * 2 * Math.PI / 0.3) },
    Bounce: function(t) {
        var u = 1 - t
        var falls = [[0, 0], [1.5, 0.75], [2.25, 0.9375], [2.625, 0.984375]]
        var fall = falls[u < 1 / 2.75 ? 0 : u < 2 / 2.75 ? 1 : u < 2.5 / 2.75 ? 2 : 3]
        u -= fall[0] / 2.75
        return 1 - (7.5625 * u * u + fall[1])
    }
}

function ease(t, easing) {
    if (easing === "SmoothStep") return t * t * (3 - 2 * t)
    if (easing === "SmootherStep") return t * t * t * (t * (t * 6 - 15) + 10)
    var parts = /^Ease(InOut|In|Out)(\w+)$/.exec(easing)
    if (!parts || !easeIns[parts[2]]) return t
    var into = easeIns[parts[2]]
    if (parts[1] === "In") return into(t)
    if (parts[1] === "Out") return 1 - into(1 - t)
    return t < 0.5 ? into(2 * t) / 2 : 1 - into(2 - 2 * t) / 2
}

// PhTween::bezier's.
function bezier(t, leave, arrive) {
    var along = function(s, a, b) {
        var r = 1 - s
        return 3 * r * r * s * a + 3 * r * s * s * b + s * s * s
    }
    var x1 = Math.max(0, Math.min(1, leave.x)), x2 = Math.max(0, Math.min(1, arrive.x))
    var low = 0, high = 1, s = t
    for (var i = 0; i < 50; ++i) {
        s = (low + high) / 2
        if (along(s, x1, x2) > t) high = s; else low = s
    }
    return along(s, leave.y, arrive.y)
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
    // One nobody gave an ease has PhKeyEase's own.
    if (a.interp === "Eased")
        return a.value + (b.value - a.value) * ease(u, a.ease ? a.ease.easing : "EaseInOutCubic")
    if (a.interp === "Handles")
        return a.value + (b.value - a.value)
             * (a.ease ? bezier(u, a.ease.leave, a.ease.arrive) : ease(u, "SmoothStep"))
    var given = a.interp === "Bezier"
    var m0 = given ? a.outTangent : autoSlope(keys, i)
    var m1 = given ? b.inTangent : autoSlope(keys, i + 1)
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
