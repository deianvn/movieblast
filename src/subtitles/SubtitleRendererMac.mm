#include "subtitles/SubtitleRenderer.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <vector>

namespace movieblast::subtitles {
void shutdownSubtitleRenderer() {}
namespace {

std::vector<std::string> splitLines(std::string_view text) {
    std::vector<std::string> lines;
    std::string cur;
    for (char ch : text) {
        if (ch == '\n') {
            if (!cur.empty()) lines.push_back(cur);
            cur.clear();
        } else if (ch != '\r') {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

CTLineRef createLineForText(
    const std::string& utf8Line,
    CTFontRef font,
    CGColorRef textColor,
    CGColorRef strokeColor,
    float strokeWidthPercent
) {
    CFStringRef str = CFStringCreateWithBytes(
        kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(utf8Line.data()),
        static_cast<CFIndex>(utf8Line.size()),
        kCFStringEncodingUTF8,
        false
    );
    if (!str) {
        return nullptr;
    }

    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault,
        4,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
    );
    CFDictionarySetValue(attrs, kCTFontAttributeName, font);
    CFDictionarySetValue(attrs, kCTForegroundColorAttributeName, textColor);
    if (strokeColor && strokeWidthPercent != 0.0f) {
        CFNumberRef sw = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &strokeWidthPercent);
        CFDictionarySetValue(attrs, kCTStrokeColorAttributeName, strokeColor);
        CFDictionarySetValue(attrs, kCTStrokeWidthAttributeName, sw);
        CFRelease(sw);
    }

    CFAttributedStringRef attrStr = CFAttributedStringCreate(kCFAllocatorDefault, str, attrs);
    CTLineRef line = attrStr ? CTLineCreateWithAttributedString(attrStr) : nullptr;
    if (attrStr) CFRelease(attrStr);
    CFRelease(attrs);
    CFRelease(str);
    return line;
}

} // namespace

RenderedSubtitleBitmap renderSubtitleUtf8(
    std::string_view utf8Text,
    int maxWidthPx,
    float fontSizePx
) {
    RenderedSubtitleBitmap result;
    const auto lines = splitLines(utf8Text);
    if (lines.empty() || maxWidthPx <= 32 || fontSizePx <= 6.0f) {
        return result;
    }

    CTFontRef font = CTFontCreateUIFontForLanguage(
        kCTFontUIFontSystem,
        static_cast<CGFloat>(fontSizePx),
        nullptr
    );
    if (!font) {
        font = CTFontCreateWithName(CFSTR("HelveticaNeue-Medium"), fontSizePx, nullptr);
    }
    if (!font) {
        return result;
    }

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    const CGFloat whiteComps[4] = { 1.0, 1.0, 1.0, 1.0 };
    const CGFloat blackComps[4] = { 0.0, 0.0, 0.0, 0.95 };
    CGColorRef whiteColor = CGColorCreate(cs, whiteComps);
    CGColorRef blackColor = CGColorCreate(cs, blackComps);

    struct MeasuredLine {
        CTLineRef strokeLine { nullptr };
        CTLineRef fillLine { nullptr };
        double width { 0.0 };
        CGFloat ascent { 0.0 };
        CGFloat descent { 0.0 };
        CGFloat leading { 0.0 };
    };

    std::vector<MeasuredLine> measured;
    measured.reserve(lines.size());

    double maxLineW = 0.0;
    double totalH = 0.0;
    const double lineGap = std::max(4.0, static_cast<double>(fontSizePx) * 0.18);

    for (const auto& textLine : lines) {
        MeasuredLine ml;
        // Positive stroke width strokes only; draw stroke pass first, then crisp white fill pass on top.
        ml.strokeLine = createLineForText(textLine, font, whiteColor, blackColor, 8.0f);
        ml.fillLine = createLineForText(textLine, font, whiteColor, nullptr, 0.0f);
        if (!ml.fillLine) {
            if (ml.strokeLine) CFRelease(ml.strokeLine);
            continue;
        }
        ml.width = CTLineGetTypographicBounds(ml.fillLine, &ml.ascent, &ml.descent, &ml.leading);
        maxLineW = std::max(maxLineW, ml.width);
        totalH += static_cast<double>(ml.ascent + ml.descent) + lineGap;
        measured.push_back(ml);
    }

    if (measured.empty()) {
        CGColorRelease(whiteColor);
        CGColorRelease(blackColor);
        CGColorSpaceRelease(cs);
        CFRelease(font);
        return result;
    }

    const int padX = 24;
    const int padY = 14;
    const int bmpW = std::clamp(static_cast<int>(std::ceil(maxLineW)) + padX * 2, 64, maxWidthPx);
    const int bmpH = std::clamp(static_cast<int>(std::ceil(totalH)) + padY * 2, 32, 360);

    result.width = bmpW;
    result.height = bmpH;
    result.rgbaPixels.assign(static_cast<std::size_t>(bmpW * bmpH * 4), 0);

    CGContextRef ctx = CGBitmapContextCreate(
        result.rgbaPixels.data(),
        static_cast<size_t>(bmpW),
        static_cast<size_t>(bmpH),
        8,
        static_cast<size_t>(bmpW * 4),
        cs,
        static_cast<uint32_t>(kCGImageAlphaPremultipliedLast) | static_cast<uint32_t>(kCGBitmapByteOrder32Big)
    );

    if (ctx) {
        CGContextSetAllowsAntialiasing(ctx, true);
        CGContextSetShouldAntialias(ctx, true);
        CGContextSetAllowsFontSmoothing(ctx, true);
        CGContextSetShouldSmoothFonts(ctx, true);

        // Soft translucent dark pill behind subtitles for bright-scene readability.
        CGContextSetRGBFillColor(ctx, 0.03, 0.05, 0.08, 0.62);
        const CGRect pillRect = CGRectMake(2.0, 2.0, bmpW - 4.0, bmpH - 4.0);
        const CGFloat radius = 10.0;
        CGPathRef pill = CGPathCreateWithRoundedRect(pillRect, radius, radius, nullptr);
        CGContextAddPath(ctx, pill);
        CGContextFillPath(ctx);
        CGPathRelease(pill);

        // CoreGraphics origin is bottom-left; draw lines from top down.
        double baselineY = static_cast<double>(bmpH - padY);
        for (const auto& ml : measured) {
            baselineY -= static_cast<double>(ml.ascent);
            const double drawX = std::max<double>(padX, (static_cast<double>(bmpW) - ml.width) * 0.5);
            if (ml.strokeLine) {
                CGContextSetTextPosition(ctx, drawX, baselineY);
                CTLineDraw(ml.strokeLine, ctx);
            }
            CGContextSetTextPosition(ctx, drawX, baselineY);
            CTLineDraw(ml.fillLine, ctx);
            baselineY -= static_cast<double>(ml.descent) + lineGap;
        }

        CGContextRelease(ctx);
    }

    for (const auto& ml : measured) {
        if (ml.strokeLine) CFRelease(ml.strokeLine);
        if (ml.fillLine) CFRelease(ml.fillLine);
    }
    CGColorRelease(whiteColor);
    CGColorRelease(blackColor);
    CGColorSpaceRelease(cs);
    CFRelease(font);
    return result;
}

} // namespace movieblast::subtitles
