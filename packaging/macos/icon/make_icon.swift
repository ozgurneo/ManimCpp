// Draws the ManimCpp application icon (1024 x 1024 PNG with transparency): the manim++ mark, a serif M with ++, a
// square, a circle and a triangle on a light plate.
//   swiftc -O packaging/macos/icon/make_icon.swift -o /tmp/make_icon && /tmp/make_icon packaging/macos/icon/icon.png
// packaging/macos/make_dmg.py turns icon.png into the .icns, and packaging/windows/make_icon.py into the Windows .ico;
// run this only to change the drawing.
import AppKit

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "icon.png"
let S: CGFloat = 1024
let ctx = CGContext(data: nil, width: Int(S), height: Int(S), bitsPerComponent: 8, bytesPerRow: 0,
                    space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
func rgb(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 255) / 255, green: CGFloat((hex >> 8) & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: a)
}
// the plate: macOS' rounded square, 824 wide in the 1024 canvas, with a soft shadow under it
let plate = CGRect(x: 100, y: 100, width: 824, height: 824)
let shape = CGPath(roundedRect: plate, cornerWidth: 185, cornerHeight: 185, transform: nil)
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 24, color: CGColor(gray: 0, alpha: 0.35))
ctx.addPath(shape); ctx.setFillColor(rgb(0x101114)); ctx.fillPath()
ctx.restoreGState()
ctx.saveGState()
ctx.addPath(shape); ctx.clip()
let bg = CGGradient(colorsSpace: nil, colors: [rgb(0xFBF8F1), rgb(0xEDE8DB)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(bg, start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 100), options: [])

// The mark, in the coordinates of the 2048 px drawing it was taken from (y downwards), scaled into the plate.
let s: CGFloat = 0.56
ctx.saveGState()
ctx.translateBy(x: 512, y: 512); ctx.scaleBy(x: s, y: -s); ctx.translateBy(x: -1023, y: -881)
func poly(_ pts: [(CGFloat, CGFloat)], _ color: CGColor) {
    ctx.move(to: CGPoint(x: pts[0].0, y: pts[0].1))
    for q in pts.dropFirst() { ctx.addLine(to: CGPoint(x: q.0, y: q.1)) }
    ctx.closePath(); ctx.setFillColor(color); ctx.fillPath()
}
let ink = rgb(0x242424)
poly([(1200, 683), (1583, 683), (1583, 1065), (1200, 1065)], rgb(0x3E4672))            // the square
ctx.setFillColor(rgb(0x74AC92)); ctx.fillEllipse(in: CGRect(x: 1153 - 228, y: 1098 - 228, width: 456, height: 456))  // the circle
// the M: a thin and a thick stem, a thick and a thin diagonal meeting on the baseline, four slab serifs
let T: CGFloat = 495, B: CGFloat = 1140, serif: CGFloat = 40
poly([(505, T), (553, T), (553, B), (505, B)], ink)
poly([(505, T), (635, T), (819.5, 1075.5), (795, B), (710, B)], ink)
poly([(1000, T), (1040, T), (795, B), (755, B)], ink)
poly([(1000, T), (1125, T), (1125, B), (1000, B)], ink)
poly([(410, T), (620, T), (620, T + serif), (410, T + serif)], ink)
poly([(410, B - serif), (650, B - serif), (650, B), (410, B)], ink)
poly([(985, T), (1215, T), (1215, T + serif), (985, T + serif)], ink)
poly([(910, B - serif), (1215, B - serif), (1215, B), (910, B)], ink)
poly([(1461, 1025), (1285, 1327), (1637, 1327)], rgb(0xDA6B50))                        // the triangle
ctx.setStrokeColor(ink); ctx.setLineWidth(24); ctx.setLineCap(.round)                   // ++
for cx in [CGFloat(1335), CGFloat(1500)] {
    ctx.move(to: CGPoint(x: cx - 62, y: 502)); ctx.addLine(to: CGPoint(x: cx + 62, y: 502))
    ctx.move(to: CGPoint(x: cx, y: 440)); ctx.addLine(to: CGPoint(x: cx, y: 564))
}
ctx.strokePath()
ctx.restoreGState()
ctx.restoreGState()
// a thin rim, as macOS icons have
ctx.addPath(shape); ctx.setStrokeColor(CGColor(gray: 0, alpha: 0.10)); ctx.setLineWidth(3); ctx.strokePath()

let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
