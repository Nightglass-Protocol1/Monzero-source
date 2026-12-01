.pragma library

// When the confirmation dialog calls a network fee high. The old rule (fee > 0.01, Monero's
// figure) marked nearly every XMZ payment "HIGH FEE" (a normal two-input payment costs about
// 0.013 XMZ), so the label meant nothing when a "Fastest" payment really cost as much as the
// amount sent (on chain: 1.824 XMZ fee for one input, 2.642 XMZ for two).
//
// High = more than 0.25 XMZ (an Automatic payment stays under 0.1 XMZ up to about ten inputs),
// or at least 10% of the amount sent. Amounts are the dialog's display strings ("1.5", "(all)").

var HIGH_FEE_XMZ = 0.25
var HIGH_FEE_SHARE = 0.10

function parse(text) {
    if (text === undefined || text === null) return NaN
    var s = String(text).trim()
    if (!/^[0-9]+(\.[0-9]+)?$/.test(s)) return NaN
    return parseFloat(s)
}

// {high: bool, percent: number or -1 when the amount is unknown, e.g. "send all"}
function check(feeText, amountText) {
    var fee = parse(feeText)
    if (!(fee > 0)) return { high: false, percent: -1 }
    var amount = parse(amountText)
    var percent = amount > 0 ? Math.round(fee * 1000 / amount) / 10 : -1
    var high = fee > HIGH_FEE_XMZ || (percent >= 0 && fee >= amount * HIGH_FEE_SHARE)
    return { high: high, percent: percent }
}
