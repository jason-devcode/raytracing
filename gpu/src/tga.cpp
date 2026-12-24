#include "tga.h"

#include <cstdio>
#include <csetjmp>
#include <jpeglib.h>
#include <png.h>

#include <fstream>
#include <iterator>

// glTF pone la v = 0 en la primera fila de la imagen, así que las filas se dejan tal cual.
// JPEG con libjpeg, que avisa de los errores llamando a una función que no debe volver.
static bool decodeJpeg(const uint8_t* data, size_t size, RgbaImage& out, std::string& error) {
    struct Failure {
        jpeg_error_mgr base;
        std::jmp_buf back;
    } failure;
    jpeg_decompress_struct c{};
    c.err = jpeg_std_error(&failure.base);
    failure.base.error_exit = [](j_common_ptr p) { std::longjmp(reinterpret_cast<Failure*>(p->err)->back, 1); };
    if (setjmp(failure.back)) {
        jpeg_destroy_decompress(&c);
        error = "JPEG no válido";
        return false;
    }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, data, static_cast<unsigned long>(size));
    jpeg_read_header(&c, TRUE);
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    out.width = c.output_width;
    out.height = c.output_height;
    out.pixels.resize(size_t(out.width) * out.height * 4);
    while (c.output_scanline < c.output_height) {
        // La fila RGB se lee al final de su hueco RGBA y se ensancha en el sitio.
        uint8_t* row = out.pixels.data() + size_t(c.output_scanline) * out.width * 4;
        uint8_t* rgb = row + out.width;
        JSAMPROW rows[1] = {rgb};
        jpeg_read_scanlines(&c, rows, 1);
        for (size_t x = 0; x < out.width; ++x) {
            const uint8_t r = rgb[3 * x], g = rgb[3 * x + 1], b = rgb[3 * x + 2];
            row[4 * x] = r;
            row[4 * x + 1] = g;
            row[4 * x + 2] = b;
            row[4 * x + 3] = 255;
        }
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    return true;
}

bool decodePng(const uint8_t* data, size_t size, RgbaImage& out, std::string& error) {
    if (size > 3 && data[0] == 0xFF && data[1] == 0xD8) return decodeJpeg(data, size, out, error);
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&img, data, size)) {
        error = std::string("PNG no válido: ") + img.message;
        return false;
    }
    img.format = PNG_FORMAT_RGBA;
    out.width = img.width;
    out.height = img.height;
    out.pixels.resize(PNG_IMAGE_SIZE(img));
    if (!png_image_finish_read(&img, nullptr, out.pixels.data(), 0, nullptr)) {
        error = std::string("PNG no válido: ") + img.message;
        png_image_free(&img);
        return false;
    }
    return true;
}

bool loadTga(const std::string& path, RgbaImage& out, std::string& error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "No se pudo abrir " + path;
        return false;
    }
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 18) {
        error = "TGA demasiado corto: " + path;
        return false;
    }
    // Cabecera de 18 bytes.
    const uint8_t idLen = d[0], colorMapType = d[1], type = d[2];
    const uint32_t w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8);
    const uint8_t bpp = d[16], desc = d[17];
    if (colorMapType != 0 || (type != 2 && type != 10) || (bpp != 24 && bpp != 32) || w == 0 || h == 0) {
        error = "TGA no soportado (sólo color verdadero de 24/32 bits): " + path;
        return false;
    }
    const size_t bytes = bpp / 8, count = size_t(w) * h;
    size_t at = 18 + idLen;
    std::vector<uint8_t> px(count * 4);
    auto readPixel = [&](size_t i) -> bool {
        if (at + bytes > d.size()) return false;
        // En el archivo van como BGR(A).
        px[4 * i] = d[at + 2];
        px[4 * i + 1] = d[at + 1];
        px[4 * i + 2] = d[at];
        px[4 * i + 3] = bytes == 4 ? d[at + 3] : 255;
        at += bytes;
        return true;
    };
    bool ok = true;
    if (type == 2) {
        for (size_t i = 0; i < count && ok; ++i) ok = readPixel(i);
    } else {
        // RLE: cada paquete es 1 byte de cabecera + 1 píxel repetido o n píxeles sueltos.
        size_t i = 0;
        while (i < count && ok) {
            if (at >= d.size()) { ok = false; break; }
            const uint8_t head = d[at++];
            const size_t n = (head & 0x7f) + 1;
            if (head & 0x80) {
                ok = readPixel(i);
                for (size_t k = 1; k < n && i + k < count; ++k)
                    for (int c = 0; c < 4; ++c) px[4 * (i + k) + c] = px[4 * i + c];
            } else {
                for (size_t k = 0; k < n && i + k < count && ok; ++k) ok = readPixel(i + k);
            }
            i += n;
        }
    }
    if (!ok) {
        error = "TGA truncado: " + path;
        return false;
    }
    // El bit 5 del descriptor dice si la primera fila es la de arriba; la queremos abajo.
    if (desc & 0x20) {
        const size_t row = size_t(w) * 4;
        for (uint32_t y = 0; y < h / 2; ++y)
            std::swap_ranges(px.begin() + y * row, px.begin() + (y + 1) * row, px.begin() + (h - 1 - y) * row);
    }
    // El bit 4 dice si las columnas van de derecha a izquierda (rarísimo, pero cuesta poco).
    if (desc & 0x10)
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w / 2; ++x)
                for (int c = 0; c < 4; ++c)
                    std::swap(px[4 * (size_t(y) * w + x) + c], px[4 * (size_t(y) * w + (w - 1 - x)) + c]);
    out.width = w;
    out.height = h;
    out.pixels.swap(px);
    return true;
}
