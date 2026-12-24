#include "engine/defaults.hpp"

namespace bt {

// A type inherits everything it does not state from the type it extends.
//   fields   suggested fields; any other field is still allowed
//   bibtex   entry type for export; import also recognizes `aliases`
const json& default_records() {
    static const json records = json::parse(R"json({
  "library": [{"id": "main", "name": "Main"}],
  "setting": [{"id": "main"}],
  "type": [
    {"id": "other", "name": "Other", "bibtex": "misc",
     "fields": ["title", "author", "date", "doi", "url", "abstract", "keywords", "language"]},
    {"id": "journal-article", "name": "Journal article", "extends": "other", "bibtex": "article",
     "fields": ["journal", "volume", "number", "pages", "publisher", "issn"]},
    {"id": "conference-paper", "name": "Conference paper", "extends": "other", "bibtex": "inproceedings",
     "aliases": ["conference"], "fields": ["booktitle", "series", "pages", "publisher", "address", "editor", "isbn"]},
    {"id": "workshop-paper", "name": "Workshop paper", "extends": "conference-paper", "fields": ["workshop"]},
    {"id": "preprint", "name": "Preprint", "extends": "other", "fields": ["eprint", "archiveprefix"]},
    {"id": "book", "name": "Book", "extends": "other", "bibtex": "book",
     "fields": ["publisher", "address", "edition", "series", "volume", "editor", "isbn"]},
    {"id": "book-chapter", "name": "Book chapter", "extends": "book", "bibtex": "incollection",
     "aliases": ["inbook"], "fields": ["booktitle", "chapter", "pages"]},
    {"id": "thesis", "name": "Thesis", "extends": "other", "bibtex": "phdthesis",
     "aliases": ["mastersthesis", "thesis"], "fields": ["school", "address"]},
    {"id": "report", "name": "Report", "extends": "other", "bibtex": "techreport",
     "aliases": ["report"], "fields": ["institution", "number", "address"]},
    {"id": "presentation", "name": "Presentation", "extends": "other", "fields": ["event", "address"]},
    {"id": "source-code", "name": "Source code", "extends": "other",
     "aliases": ["software"], "fields": ["repository", "version", "license"]},
    {"id": "dataset", "name": "Dataset", "extends": "other",
     "aliases": ["dataset"], "fields": ["version", "publisher", "license"]},
    {"id": "web-page", "name": "Web page", "extends": "other",
     "aliases": ["online", "electronic", "www"], "fields": ["accessed"]}
  ]
})json");
    return records;
}

}  // namespace bt
