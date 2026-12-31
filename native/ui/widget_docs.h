#pragma once

#include <string>
#include <vector>

namespace wde {

enum class DocLineKind {
    Paragraph = 0,
    Bullet = 1,
    Code = 2
};

struct DocLine {
    DocLineKind kind = DocLineKind::Paragraph;
    std::string text;
};

struct DocSection {
    std::string id;
    std::string title;
    std::string summary;
    std::vector<DocLine> lines;
};

const std::vector<DocSection>& widget_docs_sections();

// Returns section indices matching every whitespace-separated query token,
// ranked by title/summary/body relevance and then by original order.
std::vector<int> widget_docs_search(const std::string& query);

std::string widget_docs_lower_ascii(const std::string& text);

}  // namespace wde
