#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>

#include <cstdint>
#include <iostream>
#include <vector>

namespace {

QImage renderSvg(const QString& svgPath, int size, bool roundMask = false) {
  QSvgRenderer renderer(svgPath);
  if (!renderer.isValid()) {
    std::cerr << "Invalid SVG: " << svgPath.toStdString() << "\n";
    return {};
  }
  QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  if (roundMask) {
    QPainterPath clip;
    clip.addEllipse(0, 0, size, size);
    p.setClipPath(clip);
  }
  renderer.render(&p, QRectF(0, 0, size, size));
  p.end();
  return img;
}

bool savePng(const QImage& img, const QString& path) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  return img.save(path, "PNG");
}

// Write a standards-compliant multi-resolution Windows .ico embedding PNG frames (16..256 px).
bool writeWindowsIco(const QString& svgPath, const QString& outPath) {
  const std::vector<int> sizes = {16, 24, 32, 48, 64, 128, 256};
  std::vector<QByteArray> pngs;
  pngs.reserve(sizes.size());
  for (int sz : sizes) {
    QImage img = renderSvg(svgPath, sz, false);
    if (img.isNull()) return false;
    QByteArray ba;
    QBuffer buf(&ba);
    buf.open(QIODevice::WriteOnly);
    if (!img.save(&buf, "PNG")) return false;
    pngs.push_back(ba);
  }

  QDir().mkpath(QFileInfo(outPath).absolutePath());
  QFile f(outPath);
  if (!f.open(QIODevice::WriteOnly)) return false;

  auto writeLe16 = [&](std::uint16_t v) {
    char b[2] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
    f.write(b, 2);
  };
  auto writeLe32 = [&](std::uint32_t v) {
    char b[4] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
                 static_cast<char>((v >> 16) & 0xff), static_cast<char>((v >> 24) & 0xff)};
    f.write(b, 4);
  };

  // ICONDIR header (6 bytes)
  writeLe16(0);
  writeLe16(1); // type = 1 (ICO)
  writeLe16(static_cast<std::uint16_t>(sizes.size()));

  std::uint32_t offset = 6 + static_cast<std::uint32_t>(sizes.size()) * 16;
  for (std::size_t i = 0; i < sizes.size(); ++i) {
    const std::uint8_t dim = (sizes[i] >= 256) ? 0 : static_cast<std::uint8_t>(sizes[i]);
    const char entry[4] = {static_cast<char>(dim), static_cast<char>(dim), 0, 0};
    f.write(entry, 4);
    writeLe16(1);  // planes
    writeLe16(32); // bpp
    writeLe32(static_cast<std::uint32_t>(pngs[i].size()));
    writeLe32(offset);
    offset += static_cast<std::uint32_t>(pngs[i].size());
  }
  for (const auto& ba : pngs) f.write(ba);
  return true;
}

} // namespace

int main(int argc, char* argv[]) {
  QGuiApplication app(argc, argv);
  const QString root = QStringLiteral("/workspace/fila-dj");
  const QString brand = root + "/assets/brand";
  const QString logoSvg = brand + "/Phantom_Logo.svg";
  const QString emblemSvg = brand + "/Phantom_Emblem.svg";
  const QString iconSvg = brand + "/Phantom_App_Icon.svg";
  const QString fgSvg = brand + "/Phantom_Adaptive_Foreground.svg";
  const QString monoSvg = brand + "/Phantom_Monochrome.svg";

  // 1. Canonical master PNGs + web assets
  if (!savePng(renderSvg(logoSvg, 1024), brand + "/Phantom_Logo.png")) return 1;
  if (!savePng(renderSvg(iconSvg, 1024), brand + "/Phantom_App_Icon.png")) return 1;
  if (!savePng(renderSvg(emblemSvg, 512), brand + "/Phantom_Emblem.png")) return 1;
  if (!savePng(renderSvg(monoSvg, 512), brand + "/Phantom_Monochrome.png")) return 1;

  for (const QString& copy : {"Phantom_Logo.svg", "Phantom_Emblem.svg", "Phantom_App_Icon.svg", "Phantom_Monochrome.svg",
                              "Phantom_Logo.png", "Phantom_App_Icon.png", "Phantom_Emblem.png", "Phantom_Monochrome.png"}) {
    const QString dst = root + "/web/assets/" + copy;
    QFile::remove(dst);
    QFile::copy(brand + "/" + copy, dst);
  }

  // 2. Android launcher, round, adaptive foreground & Android 13+ monochrome mipmaps
  struct AndroidDensity { const char* name; int legacyPx; int adaptivePx; };
  const AndroidDensity densities[] = {
    {"mdpi",    48,  108},
    {"hdpi",    72,  162},
    {"xhdpi",   96,  216},
    {"xxhdpi",  144, 324},
    {"xxxhdpi", 192, 432},
  };
  const QString androidRes = root + "/native_app/android/res";
  for (const auto& d : densities) {
    const QString dir = androidRes + "/mipmap-" + d.name;
    if (!savePng(renderSvg(iconSvg, d.legacyPx, false), dir + "/ic_launcher.png")) return 2;
    if (!savePng(renderSvg(iconSvg, d.legacyPx, true), dir + "/ic_launcher_round.png")) return 2;
    if (!savePng(renderSvg(fgSvg, d.adaptivePx, false), dir + "/ic_launcher_foreground.png")) return 2;
    if (!savePng(renderSvg(monoSvg, d.adaptivePx, false), dir + "/ic_launcher_monochrome.png")) return 2;
  }
  if (!savePng(renderSvg(logoSvg, 512), androidRes + "/drawable/splash_logo.png")) return 2;

  // 3. Windows multi-resolution .ico (16..256px)
  if (!writeWindowsIco(iconSvg, root + "/native_app/resources/windows/phantom.ico")) return 3;

  // 4. Linux hicolor desktop icons (48..512px + scalable + symbolic monochrome)
  const QString linuxIcons = root + "/native_app/resources/linux/icons/hicolor";
  for (int sz : {48, 128, 256, 512}) {
    const QString p = QStringLiteral("%1/%2x%2/apps/phantom.png").arg(linuxIcons).arg(sz);
    if (!savePng(renderSvg(iconSvg, sz), p)) return 4;
  }
  QDir().mkpath(linuxIcons + "/scalable/apps");
  QFile::remove(linuxIcons + "/scalable/apps/phantom.svg");
  QFile::copy(iconSvg, linuxIcons + "/scalable/apps/phantom.svg");
  QFile::remove(linuxIcons + "/scalable/apps/phantom-symbolic.svg");
  QFile::copy(monoSvg, linuxIcons + "/scalable/apps/phantom-symbolic.svg");

  // 5. macOS iconset PNGs (ready for iconutil -c icns)
  struct MacIcon { const char* name; int px; };
  const MacIcon macIcons[] = {
    {"icon_16x16.png", 16}, {"icon_16x16@2x.png", 32},
    {"icon_32x32.png", 32}, {"icon_32x32@2x.png", 64},
    {"icon_128x128.png", 128}, {"icon_128x128@2x.png", 256},
    {"icon_256x256.png", 256}, {"icon_256x256@2x.png", 512},
    {"icon_512x512.png", 512}, {"icon_512x512@2x.png", 1024},
  };
  const QString macDir = root + "/native_app/resources/macos/phantom.iconset";
  for (const auto& m : macIcons) {
    if (!savePng(renderSvg(iconSvg, m.px), macDir + "/" + m.name)) return 5;
  }

  std::cout << "Generated all PHANTOM master, Android, Windows (.ico), Linux hicolor & macOS iconset assets OK.\n";
  return 0;
}
