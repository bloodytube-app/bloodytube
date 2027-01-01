import AppKit

let out = CommandLine.arguments[1]
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1024, pixelsHigh: 1024, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
let canvas = NSGraphicsContext.current!.cgContext

let plate = "M40.5,35H67.5A8.5,8.5 0 0 1 76,43.5V57.5A8.5,8.5 0 0 1 67.5,66C66,66 65.6,67.5 65.6,69.5V72A2.6,2.6 0 0 1 60.4,72V69.5C60.4,67.5 60,66 58,66H51C49,66 48.6,68 48.6,70.5V76A3,3 0 0 1 42.6,76V69.5C42.6,67.5 42,66 40.5,66A8.5,8.5 0 0 1 32,57.5V43.5A8.5,8.5 0 0 1 40.5,35Z"
let hem = "M40.5,35H67.5A8.5,8.5 0 0 1 75.2,39.9C73.5,41.8 71.8,38.6 69.6,38.8C67.4,39 67.6,46.5 66,46.5C64.4,46.5 64.8,38.8 62.5,38.4C56,37.4 52,39.6 46.5,38.6C44,38.2 44.4,43 42.8,43C41.2,43 41.6,38.8 39.5,38.9C37,39 35,41.8 32.8,39.9A8.5,8.5 0 0 1 40.5,35Z"
let play = "M50,45.6Q50,43.6 51.8,44.6L60.4,49.6Q62,50.5 60.4,51.4L51.8,56.4Q50,57.4 50,55.4Z"
let shines = ["M44.4,72.5V75.6", "M62.1,69.8V71.8"]

func rgb(_ hex: Int) -> CGColor {
    CGColor(srgbRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: 1)
}

func add_arc(_ path: CGMutablePath, _ r: CGFloat, _ to: CGPoint) {
    let from = path.currentPoint
    let (dx, dy) = ((to.x - from.x) / 2, (to.y - from.y) / 2)
    let half = hypot(dx, dy)
    let radius = max(r, half)
    let rise = sqrt(max(radius * radius - half * half, 0)) / half
    let mid = CGPoint(x: (from.x + to.x) / 2 - dy * rise, y: (from.y + to.y) / 2 + dx * rise)
    let start = atan2(from.y - mid.y, from.x - mid.x)
    path.addArc(center: mid, radius: radius, startAngle: start, endAngle: atan2(to.y - mid.y, to.x - mid.x), clockwise: false)
}

func outline(_ text: String) -> CGPath {
    let path = CGMutablePath()
    let scan = Scanner(string: text)
    scan.charactersToBeSkipped = CharacterSet(charactersIn: ", ")
    func n() -> CGFloat { CGFloat(scan.scanDouble()!) }
    func point() -> CGPoint { let x = n(); return CGPoint(x: x, y: n()) }
    while let verb = scan.scanCharacter() {
        switch verb {
        case "M": path.move(to: point())
        case "L": path.addLine(to: point())
        case "H": path.addLine(to: CGPoint(x: n(), y: path.currentPoint.y))
        case "V": path.addLine(to: CGPoint(x: path.currentPoint.x, y: n()))
        case "Q": let bend = point(); path.addQuadCurve(to: point(), control: bend)
        case "C": let (a, b) = (point(), point()); path.addCurve(to: point(), control1: a, control2: b)
        case "A": let r = n(); for _ in 0..<4 { _ = n() }; add_arc(path, r, point())
        default: path.closeSubpath()
        }
    }
    return path
}

canvas.translateBy(x: 0, y: 1024)
canvas.scaleBy(x: 1, y: -1)
canvas.addPath(CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 185, cornerHeight: 185, transform: nil))
canvas.clip()
canvas.translateBy(x: 100, y: 100)
let zoom: CGFloat = 824 / 72
canvas.scaleBy(x: zoom, y: zoom)
canvas.translateBy(x: -18, y: -18)
let glow = CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB), colors: [rgb(0x3a0a14), rgb(0x0a0708)] as CFArray, locations: [0, 1])!
let heart = CGPoint(x: 54, y: 50)
canvas.drawRadialGradient(glow, startCenter: heart, startRadius: 0, endCenter: heart, endRadius: 58, options: .drawsAfterEndLocation)
for (shape, color) in [(plate, 0xe0122f), (hem, 0x7a0a1c), (play, 0xffffff)] {
    canvas.addPath(outline(shape))
    canvas.setFillColor(rgb(color))
    canvas.fillPath()
}
canvas.setStrokeColor(rgb(0xffb3bd))
canvas.setLineWidth(0.9)
canvas.setLineCap(.round)
for shine in shines { canvas.addPath(outline(shine)) }
canvas.strokePath()

try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
