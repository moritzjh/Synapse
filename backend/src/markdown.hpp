#pragma once

#include <json.hpp>
#include <string>

// Conversion between note documents (TipTap JSON) and Obsidian-flavoured
// Markdown: GFM tables, task lists, ~~strike~~, ==highlight==, <u>underline</u>,
// fenced code (```mermaid renders as a diagram in Obsidian too) and images.
//
// Image sources are mapped between the backend URL (/uploads/x.png) and the
// vault-relative path (attachments/x.png). [[wikilinks]], {{cloze}} and the
// >> / :: card syntax are plain text and pass through unchanged.

std::string doc_to_markdown(const nlohmann::json& doc);
nlohmann::json markdown_to_doc(const std::string& markdown);

// More than `max` levels of arrays and objects inside each other?
bool nested_deeper(const nlohmann::json& node, int max);

// Throws if a document would make any of the functions that read notes later fail (wrong attribute
// types and the like). For content that comes from outside, after checking how deeply it is nested.
void check_doc(const nlohmann::json& doc);
