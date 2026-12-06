/**
 * @file XmlTinyXml2.cpp
 * @brief Implementation of the tinyxml2 backend (TinyXml2Attribute, TinyXml2Element, TinyXml2Document).
 * @ingroup xml
 * @details Internal file. The member functions are documented at their declarations in TK4CPP/XML/XmlTinyXml2.h.
 */
#include "TK4CPP/XML/XmlTinyXml2.h"

#include <cstddef>
#include <fstream>
#include <functional>
#include <iterator>
#include <new>
#include <set>
#include <stdexcept>
#include <string_view>

#include <tinyxml2.h>

namespace TK4CPP
{
	namespace XML
	{
		namespace detail
		{
			/**
			 * @brief Owns a tinyxml2 document plus the element nodes that are not linked into its tree.
			 *
			 * tinyxml2 frees only the nodes reachable from the document, so freshly created or detached
			 * elements are tracked here and released with the document.
			 * @invariant orphans holds exactly the element nodes that have no parent and are not part of the document tree.
			 */
			struct DocState
			{
				/**
				 * @brief The tinyxml2 document. Destroyed after the destructor body has released the orphans.
				 */
				tinyxml2::XMLDocument doc;

				/**
				 * @brief Parentless element nodes owned by this state (see the invariant above).
				 */
				std::set<tinyxml2::XMLNode*> orphans;

				/**
				 * @brief Parentless holder that owns the elements removed from the tree; created on first use.
				 * @details tinyxml2 has no public way to detach a node without deleting it, so a removed node is
				 *          moved under this holder. It is not part of the document tree.
				 */
				tinyxml2::XMLElement* holder{ nullptr };

				/**
				 * @brief Creates an empty state.
				 */
				DocState() = default;

				/**
				 * @brief Not copyable: the state owns tinyxml2 nodes.
				 */
				DocState(const DocState&) = delete;

				/**
				 * @brief Not assignable: the state owns tinyxml2 nodes.
				 */
				DocState& operator=(const DocState&) = delete;

				/**
				 * @brief Releases the detached nodes; the document is destroyed afterwards.
				 * @par Algorithm
				 * 1. For each orphan, call XMLDocument::DeleteNode(), which frees its subtree.
				 * 2. Delete the holder, which frees the elements removed from the tree.
				 *
				 * @par Complexity
				 * \f$ O(N) \f$ in the number of nodes N owned by this state.
				 */
				~DocState()
				{
					for (tinyxml2::XMLNode* node : orphans)
						doc.DeleteNode(node);
					if (holder)
						doc.DeleteNode(holder);
				}
			};
		}

		namespace
		{
			/**
			 * @brief Tells whether a byte is an ASCII letter.
			 */
			bool isAsciiAlpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

			/**
			 * @brief Tells whether a byte is an ASCII digit.
			 */
			bool isAsciiDigit(unsigned char c) { return c >= '0' && c <= '9'; }

			/**
			 * @brief Tells whether a byte may start an XML name.
			 * @details Bytes >= 0x80 are accepted as part of a UTF-8 sequence, so non-ASCII names pass this check.
			 */
			bool isNameStart(unsigned char c) { return isAsciiAlpha(c) || c == '_' || c == ':' || c >= 0x80; }

			/**
			 * @brief Tells whether a byte may appear after the first character of an XML name.
			 */
			bool isNameChar(unsigned char c)
			{
				return isNameStart(c) || isAsciiDigit(c) || c == '-' || c == '.';
			}

			/**
			 * @brief Tells whether name is a valid XML name (a practical subset of the XML Name production).
			 * @details Colons are allowed, so prefixed names such as a:b are valid. The check is ASCII-based and
			 *          accepts any byte >= 0x80, so it does not validate the Unicode ranges of the specification.
			 */
			bool validName(const std::string& name)
			{
				if (name.empty() || !isNameStart(static_cast<unsigned char>(name[0])))
					return false;
				for (std::size_t i = 1; i < name.size(); ++i)
					if (!isNameChar(static_cast<unsigned char>(name[i])))
						return false;
				return true;
			}

			/**
			 * @brief Tells whether a string contains only XML white space (space, tab, CR, LF).
			 */
			bool isBlank(std::string_view text)
			{
				for (char c : text)
					if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
						return false;
				return true;
			}

			/**
			 * @brief Concatenates the direct text and CDATA children of a node.
			 */
			std::string textOf(const tinyxml2::XMLNode* node)
			{
				std::string text;
				for (const tinyxml2::XMLNode* c = node->FirstChild(); c; c = c->NextSibling())
					if (const tinyxml2::XMLText* t = c->ToText())
						text += t->Value();
				return text;
			}

			/**
			 * @brief Returns the holder of removed elements, creating it on first use.
			 */
			tinyxml2::XMLElement* detachHolder(detail::DocState& state)
			{
				if (!state.holder) {
					state.holder = state.doc.NewElement("detached");
					if (!state.holder)
						throw std::bad_alloc();
				}
				return state.holder;
			}

			/**
			 * @brief Follows a slash-separated path of child names; null if empty, malformed or not found.
			 */
			tinyxml2::XMLElement* resolvePath(tinyxml2::XMLElement* start, const std::string& path)
			{
				if (path.empty())
					return nullptr;
				tinyxml2::XMLElement* current = start;
				std::size_t begin = 0;
				while (begin <= path.size()) {
					const std::size_t end = path.find('/', begin);
					const std::string part = path.substr(begin, end == std::string::npos ? end : end - begin);
					if (part.empty())
						return nullptr;
					current = current->FirstChildElement(part.c_str());
					if (!current)
						return nullptr;
					if (end == std::string::npos)
						return current;
					begin = end + 1;
				}
				return nullptr;
			}

			/**
			 * @brief Removes whitespace-only text from every element that has element children.
			 * @details Equivalent of libxml2's XML_PARSE_NOBLANKS for the indentation between elements. Whitespace
			 *          inside an element without element children is kept, so "<a>  </a>" keeps its value.
			 */
			void stripBlankText(tinyxml2::XMLElement* element)
			{
				const bool hasElementChild = element->FirstChildElement() != nullptr;
				for (tinyxml2::XMLNode* c = element->FirstChild(); c;) {
					tinyxml2::XMLNode* next = c->NextSibling();
					if (hasElementChild && c->ToText() && isBlank(c->Value()))
						element->DeleteChild(c);
					c = next;
				}
				for (tinyxml2::XMLElement* child = element->FirstChildElement(); child; child = child->NextSiblingElement())
					stripBlankText(child);
			}

			/**
			 * @brief Deep-copies a tinyxml2 subtree into another document; the copy is detached.
			 */
			tinyxml2::XMLElement* cloneNative(tinyxml2::XMLDocument& target, const tinyxml2::XMLElement* source)
			{
				tinyxml2::XMLElement* copy = target.NewElement(source->Name());
				if (!copy)
					throw std::bad_alloc();
				for (const tinyxml2::XMLAttribute* a = source->FirstAttribute(); a; a = a->Next())
					copy->SetAttribute(a->Name(), a->Value());
				for (const tinyxml2::XMLNode* c = source->FirstChild(); c; c = c->NextSibling()) {
					if (const tinyxml2::XMLElement* e = c->ToElement()) {
						copy->InsertEndChild(cloneNative(target, e));
					} else if (const tinyxml2::XMLText* t = c->ToText()) {
						copy->InsertEndChild(target.NewText(t->Value()));
					} else if (const tinyxml2::XMLComment* k = c->ToComment()) {
						copy->InsertEndChild(target.NewComment(k->Value()));
					}
				}
				return copy;
			}

			/**
			 * @brief Copies an element of any IXmlElement implementation into a tinyxml2 document.
			 * @return The detached copy, or nullptr if an element name is not a valid XML name.
			 */
			tinyxml2::XMLElement* cloneForeign(tinyxml2::XMLDocument& target, const IXmlElement& source)
			{
				const std::string name = source.name();
				if (!validName(name))
					return nullptr;
				tinyxml2::XMLElement* copy = target.NewElement(name.c_str());
				if (!copy)
					throw std::bad_alloc();
				for (const auto& attr : source.attributes())
					copy->SetAttribute(attr->name().c_str(), attr->value().c_str());
				const std::string text = source.value();
				if (!text.empty())
					copy->InsertEndChild(target.NewText(text.c_str()));
				for (const auto& child : source.children())
					if (child)
						if (tinyxml2::XMLElement* sub = cloneForeign(target, *child))
							copy->InsertEndChild(sub);
				return copy;
			}

			/**
			 * @brief Escapes character data for element content.
			 */
			void escapeText(std::string& out, std::string_view text)
			{
				for (char c : text) {
					switch (c) {
					case '&': out += "&amp;"; break;
					case '<': out += "&lt;"; break;
					case '>': out += "&gt;"; break;
					default: out += c; break;
					}
				}
			}

			/**
			 * @brief Escapes an attribute value; line breaks and tabs become character references so that they survive re-parsing.
			 */
			void escapeAttribute(std::string& out, std::string_view text)
			{
				for (char c : text) {
					switch (c) {
					case '&': out += "&amp;"; break;
					case '<': out += "&lt;"; break;
					case '>': out += "&gt;"; break;
					case '"': out += "&quot;"; break;
					case '\n': out += "&#10;"; break;
					case '\r': out += "&#13;"; break;
					case '\t': out += "&#9;"; break;
					default: out += c; break;
					}
				}
			}

			/**
			 * @brief Writes an element and its subtree.
			 * @param out    Output buffer.
			 * @param node   Element to write.
			 * @param depth  Nesting level, used for the indentation (two spaces per level) when @p pretty is true.
			 * @param pretty False inside mixed content, where no white space may be added.
			 * @details An element whose children are only elements and comments gets one child per line.
			 *          Any element with text children is written inline, as libxml2 does.
			 */
			void writeElement(std::string& out, const tinyxml2::XMLElement* node, int depth, bool pretty)
			{
				out += '<';
				out += node->Name();
				for (const tinyxml2::XMLAttribute* a = node->FirstAttribute(); a; a = a->Next()) {
					out += ' ';
					out += a->Name();
					out += "=\"";
					escapeAttribute(out, a->Value());
					out += '"';
				}
				if (!node->FirstChild()) {
					out += "/>";
					return;
				}
				out += '>';

				bool hasText = false;
				bool hasElement = false;
				for (const tinyxml2::XMLNode* c = node->FirstChild(); c; c = c->NextSibling()) {
					if (c->ToText())
						hasText = true;
					if (c->ToElement())
						hasElement = true;
				}
				const bool block = pretty && !hasText && hasElement;

				for (const tinyxml2::XMLNode* c = node->FirstChild(); c; c = c->NextSibling()) {
					if (block) {
						out += '\n';
						out.append(static_cast<std::size_t>(depth + 1) * 2, ' ');
					}
					if (const tinyxml2::XMLElement* e = c->ToElement()) {
						writeElement(out, e, depth + 1, pretty && block);
					} else if (const tinyxml2::XMLText* t = c->ToText()) {
						escapeText(out, t->Value());
					} else if (const tinyxml2::XMLComment* k = c->ToComment()) {
						out += "<!--";
						out += k->Value();
						out += "-->";
					}
				}
				if (block) {
					out += '\n';
					out.append(static_cast<std::size_t>(depth) * 2, ' ');
				}
				out += "</";
				out += node->Name();
				out += '>';
			}

			/**
			 * @brief Wraps a node in a TinyXml2Element that shares the document state.
			 */
			std::shared_ptr<IXmlElement> wrap(const std::shared_ptr<detail::DocState>& state, tinyxml2::XMLElement* node)
			{
				return std::make_shared<TinyXml2Element>(state, node);
			}
		}

		// ---------------------------------------------------------------- TinyXml2Attribute

		TinyXml2Attribute::TinyXml2Attribute(std::string name, std::string value)
			: m_name(std::move(name)), m_value(std::move(value)) {}

		std::string TinyXml2Attribute::name() const { return m_name; }

		std::string TinyXml2Attribute::value() const { return m_value; }

		// ----------------------------------------------------------------- TinyXml2Element

		TinyXml2Element::TinyXml2Element(std::shared_ptr<detail::DocState> state, tinyxml2::XMLElement* node)
			: m_state(std::move(state)), m_node(node) {}

		TinyXml2Element::~TinyXml2Element() = default;

		std::string TinyXml2Element::name() const { return m_node->Name(); }

		std::string TinyXml2Element::value() const { return textOf(m_node); }

		void TinyXml2Element::setName(const std::string& name)
		{
			if (validName(name))
				m_node->SetName(name.c_str());
		}

		void TinyXml2Element::setValue(const std::string& value)
		{
			for (tinyxml2::XMLNode* c = m_node->FirstChild(); c;) {
				tinyxml2::XMLNode* next = c->NextSibling();
				if (c->ToText())
					m_node->DeleteChild(c);
				c = next;
			}
			if (value.empty())
				return;
			tinyxml2::XMLText* text = m_state->doc.NewText(value.c_str());
			if (!text)
				throw std::bad_alloc();
			m_node->InsertFirstChild(text);
		}

		std::shared_ptr<IXmlElement> TinyXml2Element::parent() const
		{
			tinyxml2::XMLNode* parentNode = m_node->Parent();
			// A removed element is parked under the holder: to the user it is detached, so it has no parent.
			if (!parentNode || parentNode == m_state->holder)
				return nullptr;
			tinyxml2::XMLElement* p = parentNode->ToElement();
			return p ? wrap(m_state, p) : nullptr;
		}

		std::vector<std::shared_ptr<IXmlElement>> TinyXml2Element::children() const
		{
			std::vector<std::shared_ptr<IXmlElement>> out;
			for (tinyxml2::XMLElement* c = m_node->FirstChildElement(); c; c = c->NextSiblingElement())
				out.push_back(wrap(m_state, c));
			return out;
		}

		std::vector<std::shared_ptr<IXmlAttribute>> TinyXml2Element::attributes() const
		{
			std::vector<std::shared_ptr<IXmlAttribute>> out;
			for (const tinyxml2::XMLAttribute* a = m_node->FirstAttribute(); a; a = a->Next())
				out.push_back(std::make_shared<TinyXml2Attribute>(a->Name(), a->Value()));
			return out;
		}

		std::shared_ptr<IXmlAttribute> TinyXml2Element::attribute(const std::string& name) const
		{
			const tinyxml2::XMLAttribute* a = m_node->FindAttribute(name.c_str());
			return a ? std::make_shared<TinyXml2Attribute>(a->Name(), a->Value()) : nullptr;
		}

		void TinyXml2Element::setAttribute(const std::string& name, const std::string& value)
		{
			if (validName(name))
				m_node->SetAttribute(name.c_str(), value.c_str());
		}

		void TinyXml2Element::removeAttribute(const std::string& name)
		{
			m_node->DeleteAttribute(name.c_str());
		}

		std::shared_ptr<IXmlElement> TinyXml2Element::appendChild(const std::string& name)
		{
			if (!validName(name))
				return nullptr;
			tinyxml2::XMLElement* node = m_state->doc.NewElement(name.c_str());
			if (!node)
				throw std::bad_alloc();
			m_node->InsertEndChild(node);
			return wrap(m_state, node);
		}

		std::shared_ptr<IXmlElement> TinyXml2Element::appendElement(const std::shared_ptr<IXmlElement>& child)
		{
			auto* other = dynamic_cast<TinyXml2Element*>(child.get());
			if (!other || other->m_state != m_state)
				return nullptr;

			// Refuse to create a cycle: this element must not be inside the child.
			for (tinyxml2::XMLNode* p = m_node; p; p = p->Parent())
				if (p == other->m_node)
					return nullptr;

			// InsertEndChild() detaches the child from its previous parent (or from the holder) by itself.
			m_state->orphans.erase(other->m_node);
			m_node->InsertEndChild(other->m_node);
			return child;
		}

		void TinyXml2Element::removeChild(std::shared_ptr<IXmlElement> child)
		{
			auto* other = dynamic_cast<TinyXml2Element*>(child.get());
			if (!other || other->m_state != m_state || other->m_node->Parent() != m_node)
				return;
			detachHolder(*m_state)->InsertEndChild(other->m_node);
		}

		bool TinyXml2Element::hasChild(const std::string& path) const
		{
			return resolvePath(m_node, path) != nullptr;
		}

		std::shared_ptr<IXmlElement> TinyXml2Element::getChild(const std::string& path)
		{
			tinyxml2::XMLElement* node = resolvePath(m_node, path);
			return node ? wrap(m_state, node) : nullptr;
		}

		std::shared_ptr<IXmlElement> TinyXml2Element::getChild(const std::string& path) const
		{
			tinyxml2::XMLElement* node = resolvePath(m_node, path);
			return node ? wrap(m_state, node) : nullptr;
		}

		// --------------------------------------------------------------- TinyXml2Document

		TinyXml2Document::TinyXml2Document(const std::string& rootName)
			: m_state(std::make_shared<detail::DocState>())
		{
			if (rootName.empty())
				return;
			if (!validName(rootName))
				throw std::invalid_argument("TinyXml2Document: invalid root element name '" + rootName + "'");
			tinyxml2::XMLElement* root = m_state->doc.NewElement(rootName.c_str());
			if (!root)
				throw std::bad_alloc();
			m_state->doc.InsertEndChild(root);
		}

		TinyXml2Document::~TinyXml2Document() = default;

		std::shared_ptr<TinyXml2Document> TinyXml2Document::create(const std::string& rootName)
		{
			return std::make_shared<TinyXml2Document>(rootName);
		}

		bool TinyXml2Document::parse(const char* data, std::size_t size)
		{
			m_lastError.clear();
			auto state = std::make_shared<detail::DocState>();
			const tinyxml2::XMLError err = state->doc.Parse(data, size);
			if (err != tinyxml2::XML_SUCCESS) {
				m_lastError = "line " + std::to_string(state->doc.ErrorLineNum()) + ": " + state->doc.ErrorName();
				return false;
			}
			tinyxml2::XMLElement* root = state->doc.RootElement();
			if (!root) {
				m_lastError = "no root element";
				return false;
			}
			stripBlankText(root);
			m_state = std::move(state);
			return true;
		}

		bool TinyXml2Document::loadFromFile(const std::string& path)
		{
			return loadFromFile(std::filesystem::path(path));
		}

		bool TinyXml2Document::loadFromFile(const char* path)
		{
			return loadFromFile(std::filesystem::path(path ? path : ""));
		}

		bool TinyXml2Document::loadFromFile(const std::filesystem::path& path)
		{
			// Read here instead of letting tinyxml2 open the file, so that Unicode paths work on every platform.
			std::ifstream in(path, std::ios::binary);
			if (!in) {
				m_lastError = "cannot open file";
				return false;
			}
			std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			if (in.bad()) {
				m_lastError = "cannot read file";
				return false;
			}
			return parse(content.data(), content.size());
		}

		bool TinyXml2Document::loadFromString(const std::string& xmlContent)
		{
			return parse(xmlContent.data(), xmlContent.size());
		}

		std::shared_ptr<IXmlElement> TinyXml2Document::root() const
		{
			tinyxml2::XMLElement* node = m_state->doc.RootElement();
			return node ? wrap(m_state, node) : nullptr;
		}

		std::shared_ptr<IXmlElement> TinyXml2Document::createElement(const std::string& name)
		{
			if (!validName(name))
				return nullptr;
			tinyxml2::XMLElement* node = m_state->doc.NewElement(name.c_str());
			if (!node)
				throw std::bad_alloc();
			m_state->orphans.insert(node);
			return wrap(m_state, node);
		}

		std::string TinyXml2Document::saveToString() const
		{
			const tinyxml2::XMLElement* root = m_state->doc.RootElement();
			if (!root)
				return std::string();
			std::string out = "<?xml version=\"1.0\" encoding=\"" + m_encoding + "\"";
			if (m_standalone)
				out += " standalone=\"yes\"";
			out += "?>\n";
			writeElement(out, root, 0, true);
			out += '\n';
			return out;
		}

		std::shared_ptr<IXmlElement> TinyXml2Document::importChild(const std::shared_ptr<IXmlElement>& source)
		{
			if (!source)
				return nullptr;
			tinyxml2::XMLElement* copy = nullptr;
			if (auto* native = dynamic_cast<TinyXml2Element*>(source.get())) {
				copy = cloneNative(m_state->doc, native->m_node);
			} else {
				copy = cloneForeign(m_state->doc, *source);
				if (!copy)
					return nullptr;
			}
			m_state->orphans.insert(copy);
			return wrap(m_state, copy);
		}

		std::string TinyXml2Document::lastError() const { return m_lastError; }

		void TinyXml2Document::setEncoding(const std::string& encoding) { m_encoding = encoding; }

		void TinyXml2Document::setStandalone(bool standalone) { m_standalone = standalone; }
	}
}
