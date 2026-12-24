// bibterm-pdf: prints a document as JSON, or draws one of its pages. It is a program of its own with limits
// on time and memory, so a damaged or malicious file can harm nothing but this process.
//
//   bibterm-pdf FILE TYPE read FIRST LAST [LANGUAGES FOLDER]   pages count from 1; with languages (such as
//                                                              eng+deu) it recognizes the text of scanned
//                                                              pages
//   bibterm-pdf FILE TYPE image PAGE DPI                       a PNG
//
// `read` prints one line about the document and then one per page, so everything before a problem is usable.

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <sys/resource.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

using json = nlohmann::json;

static fz_context* ctx;

// MuPDF reports errors with longjmp. What the failed code had allocated is lost, which does not matter here.
template <class F>
static std::string attempt(F&& action) {
    std::string problem;
    fz_try(ctx) { action(); }
    fz_catch(ctx) { problem = fz_caught_message(ctx); }
    return problem;
}

static void print(const json& line) {
    std::cout << line.dump(-1, ' ', false, json::error_handler_t::replace) << "\n" << std::flush;
}

static json box(const fz_rect& r) {
    json out = json::array();
    for (float v : {r.x0, r.y0, r.x1, r.y1}) out.push_back(std::round(static_cast<double>(v) * 10) / 10);
    return out;
}

// ---------- The document ----------

static void add_outline(json& out, const fz_outline* entry, fz_document* document, int level) {
    for (; entry && out.size() < 5000 && level < 20; entry = entry->next) {
        out.push_back({{"title", entry->title ? entry->title : ""},
                       {"page", fz_page_number_from_location(ctx, document, entry->page) + 1},
                       {"level", level}});
        add_outline(out, entry->down, document, level + 1);
    }
}

static json describe(fz_document* document, int pages) {
    json out{{"pages", pages}, {"info", json::object()}, {"outline", json::array()}};
    for (auto key : {"Title", "Author", "Subject", "Keywords", "CreationDate"}) {
        char value[4000];
        attempt([&] {
            if (fz_lookup_metadata(ctx, document, (std::string("info:") + key).c_str(), value, sizeof value) >
                1)
                out["info"][key] = value;
        });
    }
    attempt([&] { add_outline(out["outline"], fz_load_outline(ctx, document), document, 0); });
    attempt([&] {
        pdf_document* pdf = pdf_document_from_fz_document(ctx, document);
        pdf_obj* metadata =
            pdf ? pdf_dict_getl(ctx, pdf_trailer(ctx, pdf), PDF_NAME(Root), PDF_NAME(Metadata), nullptr)
                : nullptr;
        if (!metadata) return;
        unsigned char* data = nullptr;
        const size_t size = fz_buffer_storage(ctx, pdf_load_stream(ctx, metadata), &data);
        out["xmp"] = std::string(reinterpret_cast<char*>(data), std::min(size, size_t{200'000}));
    });
    return out;
}

// ---------- A page ----------

// The page as text. For recognition, it is drawn at 300 dpi first; `scale` tells how much larger that is.
static fz_stext_page* page_text(fz_page* page, const char* languages, const char* folder, float& scale) {
    fz_stext_options options{};
    options.flags = FZ_STEXT_CLIP;
    scale = 1;
    if (!languages) return fz_new_stext_page_from_page(ctx, page, &options);
    const fz_rect size = fz_bound_page(ctx, page);
    scale = std::min(300 / 72.f, 4500 / std::max({size.x1 - size.x0, size.y1 - size.y0, 1.f}));
    const fz_matrix matrix = fz_scale(scale, scale);
    const fz_rect area = fz_transform_rect(size, matrix);
    fz_stext_page* text = fz_new_stext_page(ctx, area);
    fz_device* to_text = fz_new_stext_device(ctx, text, &options);
    // Without mode 3 Tesseract takes the page for one block of text and mixes its columns.
    fz_options* layout = fz_new_options(ctx, "tessedit_pageseg_mode=3");
    fz_device* recognize = fz_new_ocr_device_with_options(ctx, to_text, matrix, area, 1, languages, folder,
                                                          nullptr, nullptr, layout);
    fz_run_page(ctx, page, recognize, matrix, nullptr);
    fz_close_device(ctx, recognize);
    fz_close_device(ctx, to_text);
    return text;
}

template <class F>
static void each_line(const fz_stext_page* text, F&& action) {
    for (auto* block = text->first_block; block; block = block->next)
        if (block->type == FZ_STEXT_BLOCK_TEXT)
            for (auto* line = block->u.t.first_line; line; line = line->next) action(block, line);
}

static void add_character(std::string& text, int character) {
    char bytes[8];
    if (character >= ' ') text.append(bytes, static_cast<size_t>(fz_runetochar(bytes, character)));
}

// [[line, ...], ...]: lines grouped into the blocks they are printed in.
static json blocks(const fz_stext_page* text, float scale) {
    json out = json::array();
    const fz_stext_block* last = nullptr;
    each_line(text, [&](const fz_stext_block* block, const fz_stext_line* line) {
        std::string characters;
        float size = 0;
        for (auto* c = line->first_char; c; c = c->next) {
            add_character(characters, c->c);
            if (c->c > ' ') size = std::max(size, c->size / scale);
        }
        if (size == 0) return;
        // Recognition makes up a size for each word. The height of the line is closer to the truth.
        if (scale > 1) size = (line->bbox.y1 - line->bbox.y0) / scale;
        json entry{{"text", characters},
                   {"size", std::round(static_cast<double>(size) * 10) / 10},
                   {"box", box(fz_transform_rect(line->bbox, fz_scale(1 / scale, 1 / scale)))}};
        if (std::abs(line->dir.y) > 0.1 || line->wmode) entry["turned"] = true;
        if (block != last) out.push_back(json::array());
        out.back().push_back(entry);
        last = block;
    });
    return out;
}

// Highlights and comments, with the text they mark.
static json annotations(fz_page* page, const fz_stext_page* text) {
    json out = json::array();
    pdf_page* pdf = pdf_page_from_fz_page(ctx, page);
    for (pdf_annot* a = pdf ? pdf_first_annot(ctx, pdf) : nullptr; a; a = pdf_next_annot(ctx, a)) {
        json entry{{"type", pdf_string_from_annot_type(ctx, pdf_annot_type(ctx, a))},
                   {"text", pdf_annot_contents(ctx, a)},
                   {"box", box(pdf_bound_annot(ctx, a))}};
        if (pdf_annot_has_author(ctx, a)) entry["author"] = pdf_annot_author(ctx, a);
        if (pdf_annot_has_quad_points(ctx, a)) {
            std::string marked;
            for (int i = 0; i < pdf_annot_quad_point_count(ctx, a); ++i) {
                const fz_rect area = fz_rect_from_quad(pdf_annot_quad_point(ctx, a, i));
                each_line(text, [&](const fz_stext_block*, const fz_stext_line* line) {
                    for (auto* c = line->first_char; c; c = c->next) {
                        const fz_rect r = fz_rect_from_quad(c->quad);
                        if (fz_is_point_inside_rect({(r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2}, area))
                            add_character(marked, c->c);
                    }
                });
                marked += ' ';
            }
            entry["marked"] = marked.substr(0, marked.size() - (marked.empty() ? 0 : 1));
        }
        out.push_back(entry);
    }
    return out;
}

static json read_page(fz_document* document, int number, const char* languages, const char* folder) {
    json out{{"page", number},
             {"blocks", json::array()},
             {"links", json::array()},
             {"annotations", json::array()}};
    const std::string problem = attempt([&] {
        fz_page* page = fz_load_page(ctx, document, number - 1);
        out["size"] = box(fz_bound_page(ctx, page));
        attempt([&] {
            for (fz_link* link = fz_load_links(ctx, page); link; link = link->next)
                if (link->uri) out["links"].push_back({{"uri", link->uri}, {"box", box(link->rect)}});
        });
        float scale = 1;
        fz_stext_page* text = page_text(page, languages, folder, scale);
        out["blocks"] = blocks(text, scale);
        if (!languages) attempt([&] { out["annotations"] = annotations(page, text); });
        fz_drop_stext_page(ctx, text);
        fz_drop_page(ctx, page);
    });
    if (!problem.empty()) out["error"] = problem;
    return out;
}

static void draw_page(fz_document* document, int number, float dpi) {
    fz_page* page = fz_load_page(ctx, document, number - 1);
    const fz_rect area = fz_bound_page(ctx, page);
    // A page can claim to be kilometres wide.
    const float side = std::max({area.x1 - area.x0, area.y1 - area.y0, 1.f}) / 72;
    const float scale = std::min(std::max(dpi, 1.f), 10000 / side) / 72;
    fz_pixmap* image = fz_new_pixmap_from_page(ctx, page, fz_scale(scale, scale), fz_device_rgb(ctx), 0);
    unsigned char* data = nullptr;
    const size_t size =
        fz_buffer_storage(ctx, fz_new_buffer_from_pixmap_as_png(ctx, image, fz_default_color_params), &data);
    std::fwrite(data, 1, size, stdout);
}

int main(int argc, char** argv) {
    const std::string command = argc > 3 ? argv[3] : "";
    if (!(command == "read" && (argc == 6 || argc == 8)) && !(command == "image" && argc == 6)) {
        std::fputs("bibterm-engine uses this program to read documents\n", stderr);
        return 2;
    }
    auto limit = [](auto what, rlim_t value) {
        const rlimit both{value, value};
        setrlimit(what, &both);
    };
    // No dump of a private document. With 0, the system's crash handler would still get one.
    limit(RLIMIT_CORE, 1);
    limit(RLIMIT_FSIZE, 0);  // the output goes into a pipe
    limit(RLIMIT_CPU, 1200);
#ifndef __SANITIZE_ADDRESS__
    limit(RLIMIT_AS, rlim_t{3} << 30);
#endif

    ctx = fz_new_context(nullptr, nullptr, 128 << 20);
    if (!ctx) return 1;
    fz_set_warning_callback(ctx, [](void*, const char*) {}, nullptr);
    fz_set_error_callback(ctx, [](void*, const char*) {}, nullptr);
    const std::string problem = attempt([&] {
        fz_register_document_handlers(ctx);
        fz_document* document = fz_open_document_with_stream(ctx, argv[2], fz_open_file(ctx, argv[1]));
        if (fz_needs_password(ctx, document) && !fz_authenticate_password(ctx, document, ""))
            fz_throw(ctx, FZ_ERROR_GENERIC, "it needs a password");
        const int pages = fz_count_pages(ctx, document), first = std::atoi(argv[4]);
        if (command == "image") return draw_page(document, first, static_cast<float>(std::atof(argv[5])));
        print(describe(document, pages));
        for (int i = std::max(first, 1); i <= std::min(pages, std::atoi(argv[5])); ++i)
            print(read_page(document, i, argc == 8 ? argv[6] : nullptr, argc == 8 ? argv[7] : nullptr));
    });
    // Cleaning up would take time and gain nothing.
    if (problem.empty()) std::_Exit(std::fflush(stdout) == 0 && std::cout.flush() ? 0 : 1);
    std::fprintf(stderr, "%s\n", problem.c_str());
    std::_Exit(1);
}
