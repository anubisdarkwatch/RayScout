package lcd

import (
	"bytes"
	_ "embed"
	"image/jpeg"
	"sync"
)

const (
	Width      = 128
	Height     = 128
	FrameBytes = Width * Height * 2

	// RayhunterStripHeight is the top pixel band reserved for EFF Rayhunter's
	// native green/red indicator bar in Coexist mode.
	RayhunterStripHeight = 16
)

// Tactical Cyber-HUD RGB565 color palette tuned for the Orbic ST7735S 128x128 panel.
const (
	ColBlack      uint16 = 0x0000
	ColBg         uint16 = 0x0000
	ColCard       uint16 = 0x08A3 // Deep tactical navy card fill (#09141C)
	ColCardAlt    uint16 = 0x10C4 // Slightly lifted card fill (#101A24)
	ColBorder     uint16 = 0x1A6B // Crisp muted cyan-slate border (#1C4D5C)
	ColGreen      uint16 = 0x0761 // Lopaka ALL CLEAR vivid green
	ColGreenDark  uint16 = 0x0240 // Deep emerald pill fill
	ColCyan       uint16 = 0x05FA // Lopaka telemetry cyan
	ColCyanDark   uint16 = 0x01C6 // Deep cyan pill fill
	ColSky        uint16 = 0x3E5F // Bright sky-blue accent (BLE)
	ColAmber      uint16 = 0xFFE0 // Vivid yellow-gold WARN alert
	ColAmberDark  uint16 = 0x2120 // Subtle dark gold pill fill
	ColRed        uint16 = 0xF800 // HIGH / Stingray alert red
	ColRedBright  uint16 = 0xFA28 // High-contrast coral red text
	ColRedDark    uint16 = 0x3800 // Deep crimson pill fill
	ColDim        uint16 = 0x7BEF // Crisp readable slate gray for labels / inactive dots
	ColWhite      uint16 = 0xFFFF // Pure white primary values
)

//go:embed owl_116.jpg
var owlSplashJPG []byte

var (
	owlOnce   sync.Once
	owlPixels []uint16
	owlW      int
	owlH      int
)

// RGB565 packs 8-bit R, G, B into 16-bit RGB565.
func RGB565(r, g, b uint8) uint16 {
	return uint16(r&0xF8)<<8 | uint16(g&0xFC)<<3 | uint16(b)>>3
}

func loadOwlLogo() ([]uint16, int, int) {
	owlOnce.Do(func() {
		img, err := jpeg.Decode(bytes.NewReader(owlSplashJPG))
		if err != nil {
			return
		}
		b := img.Bounds()
		owlW = b.Dx()
		owlH = b.Dy()
		owlPixels = make([]uint16, owlW*owlH)
		for y := 0; y < owlH; y++ {
			for x := 0; x < owlW; x++ {
				r, g, bl, _ := img.At(b.Min.X+x, b.Min.Y+y).RGBA()
				owlPixels[y*owlW+x] = RGB565(uint8(r>>8), uint8(g>>8), uint8(bl>>8))
			}
		}
	})
	return owlPixels, owlW, owlH
}

// Canvas is a 128x128 16-bit little-endian RGB565 framebuffer matching /dev/fb0 on Orbic RC400L.
type Canvas struct {
	buf [FrameBytes]byte
}

// Fill sets the entire 128x128 framebuffer to color.
func (c *Canvas) Fill(color uint16) {
	c.FillRect(0, 0, Width, Height, color)
}

// SetPixel sets a single pixel if within bounds.
func (c *Canvas) SetPixel(x, y int, color uint16) {
	if x < 0 || x >= Width || y < 0 || y >= Height {
		return
	}
	off := (y*Width + x) * 2
	c.buf[off] = byte(color & 0xFF)
	c.buf[off+1] = byte(color >> 8)
}

// Pixel returns the RGB565 color at (x, y).
func (c *Canvas) Pixel(x, y int) uint16 {
	if x < 0 || x >= Width || y < 0 || y >= Height {
		return 0
	}
	off := (y*Width + x) * 2
	return uint16(c.buf[off]) | uint16(c.buf[off+1])<<8
}

// FillRect draws a filled rectangle clipped to the 128x128 bounds.
func (c *Canvas) FillRect(x, y, w, h int, color uint16) {
	if w <= 0 || h <= 0 {
		return
	}
	x0 := maxInt(0, x)
	y0 := maxInt(0, y)
	x1 := minInt(Width, x+w)
	y1 := minInt(Height, y+h)
	if x0 >= x1 || y0 >= y1 {
		return
	}
	lo := byte(color & 0xFF)
	hi := byte(color >> 8)
	for py := y0; py < y1; py++ {
		row := py * Width * 2
		for px := x0; px < x1; px++ {
			off := row + px*2
			c.buf[off] = lo
			c.buf[off+1] = hi
		}
	}
}

// DrawHLine draws a horizontal 1px line.
func (c *Canvas) DrawHLine(x, y, w int, color uint16) {
	c.FillRect(x, y, w, 1, color)
}

// DrawVLine draws a vertical 1px line.
func (c *Canvas) DrawVLine(x, y, h int, color uint16) {
	c.FillRect(x, y, 1, h, color)
}

// DrawRect draws a 1px rectangle outline.
func (c *Canvas) DrawRect(x, y, w, h int, color uint16) {
	if w <= 0 || h <= 0 {
		return
	}
	c.DrawHLine(x, y, w, color)
	c.DrawHLine(x, y+h-1, w, color)
	c.DrawVLine(x, y, h, color)
	c.DrawVLine(x+w-1, y, h, color)
}

// FillRoundRect draws a filled chamfered/rounded-corner rectangle (1px clipped corners).
func (c *Canvas) FillRoundRect(x, y, w, h int, color uint16) {
	if w <= 2 || h <= 2 {
		c.FillRect(x, y, w, h, color)
		return
	}
	c.FillRect(x+1, y, w-2, 1, color)
	c.FillRect(x, y+1, w, h-2, color)
	c.FillRect(x+1, y+h-1, w-2, 1, color)
}

// DrawRoundRect draws a 1px chamfered/rounded-corner border.
func (c *Canvas) DrawRoundRect(x, y, w, h int, color uint16) {
	if w <= 2 || h <= 2 {
		c.DrawRect(x, y, w, h, color)
		return
	}
	c.DrawHLine(x+1, y, w-2, color)
	c.DrawHLine(x+1, y+h-1, w-2, color)
	c.DrawVLine(x, y+1, h-2, color)
	c.DrawVLine(x+w-1, y+1, h-2, color)
}

// DrawCard draws a filled rounded card with a crisp 1px border.
func (c *Canvas) DrawCard(x, y, w, h int, fill, border uint16) {
	c.FillRoundRect(x, y, w, h, fill)
	c.DrawRoundRect(x, y, w, h, border)
}

// DrawStringCenteredIn draws text horizontally centered inside the box [x, x+w).
func (c *Canvas) DrawStringCenteredIn(s string, x, y, w int, color uint16, scale int) {
	if scale < 1 {
		scale = 1
	}
	maxChars := (w - 4) / (6 * scale)
	if maxChars < 1 {
		maxChars = 1
	}
	if len(s) > maxChars {
		if maxChars > 2 {
			s = s[:maxChars-1] + "."
		} else {
			s = s[:maxChars]
		}
	}
	tw := MeasureString(s, scale)
	tx := x + (w-tw)/2
	if tx < x {
		tx = x
	}
	c.DrawString(s, tx, y, color, scale)
}

// DrawRGB565Bitmap blits an RGB565 pixel array at (x, y).
func (c *Canvas) DrawRGB565Bitmap(x, y, w, h int, pixels []uint16) {
	if len(pixels) < w*h {
		return
	}
	for py := 0; py < h; py++ {
		dy := y + py
		if dy < 0 || dy >= Height {
			continue
		}
		for px := 0; px < w; px++ {
			dx := x + px
			if dx < 0 || dx >= Width {
				continue
			}
			c.SetPixel(dx, dy, pixels[py*w+px])
		}
	}
}

// MeasureString returns the pixel width of s rendered with font5x7 at scale.
func MeasureString(s string, scale int) int {
	if scale < 1 {
		scale = 1
	}
	if len(s) == 0 {
		return 0
	}
	return len(s)*6*scale - scale
}

// DrawString renders ASCII text at (x, y) using the 5x7 GLCD font.
func (c *Canvas) DrawString(s string, x, y int, color uint16, scale int) {
	if scale < 1 {
		scale = 1
	}
	cx := x
	for i := 0; i < len(s); i++ {
		ch := s[i]
		if ch < 0x20 || ch > 0x7E {
			ch = '?'
		}
		glyph := font5x7[ch-0x20]
		for col := 0; col < 5; col++ {
			bits := glyph[col]
			if bits == 0 {
				continue
			}
			for row := 0; row < 7; row++ {
				if (bits>>uint(row))&1 != 0 {
					if scale == 1 {
						c.SetPixel(cx+col, y+row, color)
					} else {
						c.FillRect(cx+col*scale, y+row*scale, scale, scale, color)
					}
				}
			}
		}
		cx += 6 * scale
	}
}

// DrawStringCentered draws text horizontally centered on the 128px screen,
// truncating cleanly with a 1-char bezel margin (max 19 chars at scale 1).
func (c *Canvas) DrawStringCentered(s string, y int, color uint16, scale int) {
	if scale < 1 {
		scale = 1
	}
	maxChars := (Width - 10) / (6 * scale)
	if maxChars < 1 {
		maxChars = 1
	}
	if len(s) > maxChars {
		if maxChars > 2 {
			s = s[:maxChars-1] + "."
		} else {
			s = s[:maxChars]
		}
	}
	w := MeasureString(s, scale)
	x := (Width - w) / 2
	if x < 0 {
		x = 0
	}
	c.DrawString(s, x, y, color, scale)
}

// InvertColors XORs every pixel in the framebuffer with 0xFFFF (for inverted ST7735S glass revisions).
func (c *Canvas) InvertColors() {
	for i := range c.buf {
		c.buf[i] ^= 0xFF
	}
}

// Bytes returns a copy of the 32,768-byte little-endian RGB565 framebuffer.
func (c *Canvas) Bytes() []byte {
	out := make([]byte, FrameBytes)
	copy(out, c.buf[:])
	return out
}

// SliceRows returns a direct slice view of rows [startY, Height) in raw RGB565 bytes.
func (c *Canvas) SliceRows(startY int) []byte {
	if startY < 0 {
		startY = 0
	}
	if startY >= Height {
		return nil
	}
	return c.buf[startY*Width*2:]
}

func minInt(a, b int) int {
	if a < b {
		return a
	}
	return b
}

func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}
