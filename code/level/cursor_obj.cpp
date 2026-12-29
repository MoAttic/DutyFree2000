// SPDX-License-Identifier: GPL-3.0-or-later
// The open files of a cursor: the OBJ mesh with its colors, and the PNG textures.
#include "cursor_models.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
/** The digits that bring a float back as it was. */
constexpr int kFloatDigits = 9;
/** The most triangles an edited model is taken with. */
constexpr size_t kMaxFaces = 16384;

/** The numbered lines of one kind in an OBJ file. A line that is there is not written again. */
class NumberedLines {
  public:
    /** Starts without a line of a kind such as v. */
    explicit NumberedLines(const char *kind) : kind_(kind) {}
    /** The number of a line, counted from one. */
    size_t number(std::span<const float> values) {
        std::ostringstream line;
        line.precision(kFloatDigits);
        line << kind_;
        for (const float value : values) {
            line << ' ' << value;
        }
        line << '\n';
        const auto [at, added] = known_.try_emplace(line.str(), known_.size() + 1);
        if (added) {
            text_ += at->first;
        }
        return at->second;
    }
    /** All lines in order. */
    const std::string &text() const {
        return text_;
    }

  private:
    const char *kind_;
    std::map<std::string, size_t> known_;
    std::string text_;
};

/** Throws unless a fact of an OBJ file holds. */
void require(bool fact) {
    if (!fact) {
        throw std::runtime_error("A cursor model is no OBJ file that the game can read");
    }
}

/** Reads numbers that a line must have. */
void take_numbers(std::istream &words, std::span<float> out) {
    for (float &value : out) {
        require(static_cast<bool>(words >> value) && std::isfinite(value));
    }
}

/** The element an index names. A negative one counts from the end. */
template <class T> const T &named(const std::vector<T> &from, int64_t index) {
    const auto count = static_cast<int64_t>(from.size());
    const int64_t at = index < 0 ? count + index : index - 1;
    require(index != 0 && at >= 0 && at < count);
    return from[static_cast<size_t>(at)];
}

/** Gathers the triangles of an OBJ file from its statements. */
class ObjMesh {
  public:
    /** Takes one statement. Groups, materials, normals and comments change nothing. */
    void take(std::istream &words) {
        std::string kind;
        words >> kind;
        if (kind == "v") {
            take_place(words);
        } else if (kind == "vt") {
            take_numbers(words, coords_.emplace_back());
        } else if (kind == "f") {
            take_face(words);
        }
    }
    /** Gives the triangles away. */
    std::vector<ModelTriangle> triangles() {
        require(!triangles_.empty());
        return std::move(triangles_);
    }

  private:
    /** Takes a place and the color behind it, which is white when there is none. */
    void take_place(std::istream &words) {
        ModelCorner &made = places_.emplace_back();
        take_numbers(words, made.place);
        made.tint.fill(1.0f);
        std::array<float, kModelAxes> tint{};
        if (words >> tint[0] >> tint[1] >> tint[2]) {
            made.tint = tint;
        }
    }
    /** The corner a face names, such as 3, 3/2 or 3/2/1. */
    ModelCorner corner(const std::string &word) const {
        std::istringstream in(word);
        int64_t place = 0, coord = 0;
        require(static_cast<bool>(in >> place));
        ModelCorner out = named(places_, place);
        if (in.peek() == '/') {
            in.get();
            if (in >> coord) {
                out.uv = named(coords_, coord);
            }
        }
        return out;
    }
    /** Cuts a face into triangles around its first corner. */
    void take_face(std::istream &words) {
        std::vector<ModelCorner> corners;
        for (std::string word; words >> word;) {
            corners.push_back(corner(word));
        }
        require(corners.size() > 2);
        for (size_t i = 1; i + 1 < corners.size(); ++i) {
            const ModelTriangle made{{corners[0], corners[i], corners[i + 1]}, 0};
            if (has_area(made)) {
                triangles_.push_back(made);
            }
        }
        require(triangles_.size() <= kMaxFaces);
    }

    std::vector<ModelCorner> places_;
    std::vector<std::array<float, 2>> coords_;
    std::vector<ModelTriangle> triangles_;
};
} // namespace

std::string write_obj(const std::vector<ModelTriangle> &model) {
    NumberedLines places("v"), coords("vt");
    std::string faces;
    for (const ModelTriangle &t : model) {
        faces += 'f';
        for (const ModelCorner &c : t.corners) {
            const std::array<float, kModelAxes + kModelAxes> place{
                c.place[0], c.place[1], c.place[2], c.tint[0], c.tint[1], c.tint[2]};
            faces += ' ' + std::to_string(places.number(place)) + '/' +
                     std::to_string(coords.number(c.uv));
        }
        faces += '\n';
    }
    return "# A mouse cursor of DutyFree2000. A place carries its color as red, green and blue.\n" +
           places.text() + coords.text() + faces;
}

std::vector<ModelTriangle> read_obj(std::string_view text) {
    ObjMesh mesh;
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        std::istringstream words{std::string(text.substr(0, end))};
        mesh.take(words);
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return mesh.triangles();
}

png::Picture png_picture(const dfs::sys::MenuImage &image) {
    png::Picture out{static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), {}};
    out.rgba.resize(image.texels.size() * sizeof(uint32_t));
    // A texel holds red in its lowest byte, and every host is little endian.
    std::memcpy(out.rgba.data(), image.texels.data(), out.rgba.size());
    return out;
}

dfs::sys::MenuImage menu_image(const png::Picture &picture) {
    dfs::sys::MenuImage out{static_cast<int>(picture.width), static_cast<int>(picture.height), {}};
    out.texels.resize(picture.rgba.size() / sizeof(uint32_t));
    std::memcpy(out.texels.data(), picture.rgba.data(), picture.rgba.size());
    return out;
}

CursorModel load_cursor(const TextureReader &read, const CursorFiles &files) {
    const std::vector<uint8_t> mesh = read(files.model);
    CursorModel out{read_obj({reinterpret_cast<const char *>(mesh.data()), mesh.size()}), {}};
    for (const char *texture : files.textures) {
        if (texture != nullptr) {
            out.textures.push_back(menu_image(png::decode(read(texture))));
        }
    }
    return out;
}

} // namespace df::level
