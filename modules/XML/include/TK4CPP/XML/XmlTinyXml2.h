#pragma once

/**
 * @file XmlTinyXml2.h
 * @brief TinyXml2 backend of the XML module: TinyXml2Attribute, TinyXml2Element and TinyXml2Document.
 * @ingroup xml
 * @details
 * This is an alternative to the libxml2 backend in XmlLibxml2.h. Only one backend is compiled into a
 * given build, selected at configure time with `TK4CPP_XML_BACKEND=TINYXML2`. tinyxml2 is a private
 * implementation detail: no tinyxml2 header is part of this interface.
 *
 * @par Behaviour that differs from the libxml2 backend
 * - Output is always UTF-8. setEncoding() changes only the encoding name written in the XML declaration,
 *   so use it only with UTF-8 compatible names (for example "UTF-8" or "US-ASCII").
 * - Names are validated with a built-in check of the XML Name production, not by an XML library.
 * - DOCTYPE declarations are not processed, so external entities are never loaded.
 */

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "TK4CPP/XML/Export.h"
#include "TK4CPP/XML/XML.h"

namespace tinyxml2
{
	class XMLElement;
}

namespace TK4CPP
{
	namespace XML
	{
		namespace detail
		{
			struct DocState;
		}

		/**
		 * @class TinyXml2Attribute
		 * @ingroup xml
		 * @brief Name/value snapshot of an attribute.
		 * @details Attributes are returned by value: changing the element afterwards does not change the snapshot.
		 */
		class TK4CPP_XML_EXPORT TinyXml2Attribute final : public IXmlAttribute
		{
		public:
			/**
			 * @brief Creates an attribute snapshot.
			 * @param name  Attribute name.
			 * @param value Attribute value, already unescaped.
			 */
			TinyXml2Attribute(std::string name, std::string value);

			/**
			 * @brief Returns the attribute name.
			 * @return The name as stored when the snapshot was taken.
			 */
			std::string name() const override;

			/**
			 * @brief Returns the attribute value.
			 * @return The unescaped value as stored when the snapshot was taken.
			 */
			std::string value() const override;

		private:
			std::string m_name;  ///< Attribute name.
			std::string m_value; ///< Attribute value.
		};

		/**
		 * @class TinyXml2Element
		 * @ingroup xml
		 * @brief Element node of a TinyXml2Document.
		 * @details
		 * Instances are created by TinyXml2Document and by the element's own factory methods; the public
		 * constructor exists only so that they can be created with @c std::make_shared. Each element keeps
		 * its document alive, so it stays valid after the document is destroyed or reloaded.
		 */
		class TK4CPP_XML_EXPORT TinyXml2Element final : public IXmlElement
		{
		public:
			using IXmlElement::setValue;

			/**
			 * @brief Wraps a node of a document.
			 * @param state Document state that owns the node; shared, so the document stays alive.
			 * @param node  The wrapped node. Must belong to the document of @p state and must not be null.
			 */
			TinyXml2Element(std::shared_ptr<detail::DocState> state, tinyxml2::XMLElement* node);

			/**
			 * @brief Releases this handle; the node itself is owned by the document.
			 */
			~TinyXml2Element() override;

			/**
			 * @brief Returns the element name.
			 * @return The name exactly as written in the source (prefixes are kept lexically).
			 */
			std::string name() const override;

			/**
			 * @brief Returns the text content of the element.
			 * @return The concatenation of the element's direct text and CDATA children. Child elements are ignored.
			 */
			std::string value() const override;

			/**
			 * @brief Renames the element.
			 * @param name New name. Invalid names are ignored and the element keeps its name.
			 */
			void setName(const std::string& name) override;

			/**
			 * @brief Replaces the text content of the element.
			 * @param value New text. Existing text children are removed; an empty value leaves no text.
			 * @note Child elements are kept.
			 */
			void setValue(const std::string& value) override;

			/**
			 * @brief Returns the parent element.
			 * @return The parent, or nullptr for the root element and for detached elements.
			 */
			std::shared_ptr<IXmlElement> parent() const override;

			/**
			 * @brief Returns the direct child elements, in document order.
			 * @return A snapshot of the child elements; text and comments are not included.
			 */
			std::vector<std::shared_ptr<IXmlElement>> children() const override;

			/**
			 * @brief Returns the attributes, in document order.
			 * @return A snapshot of every attribute.
			 */
			std::vector<std::shared_ptr<IXmlAttribute>> attributes() const override;

			/**
			 * @brief Looks up an attribute by name.
			 * @param name Attribute name.
			 * @return A snapshot of the attribute, or nullptr if it does not exist.
			 */
			std::shared_ptr<IXmlAttribute> attribute(const std::string& name) const override;

			/**
			 * @brief Sets an attribute, creating it if needed.
			 * @param name  Attribute name; invalid names are ignored.
			 * @param value Attribute value.
			 * @note An existing attribute keeps its position.
			 */
			void setAttribute(const std::string& name, const std::string& value) override;

			/**
			 * @brief Removes an attribute if it exists.
			 * @param name Attribute name.
			 */
			void removeAttribute(const std::string& name) override;

			/**
			 * @brief Creates a new child element at the end of the child list.
			 * @param name Name of the new element; invalid names give nullptr.
			 * @return The new child, or nullptr if @p name is not a valid XML name.
			 */
			std::shared_ptr<IXmlElement> appendChild(const std::string& name) override;

			/**
			 * @brief Moves an element of the same document to the end of this element's child list.
			 * @param child Element to move. If it has a parent, it is detached from that parent first.
			 * @return @p child on success; nullptr if @p child is of another document, is not an element
			 *         of this backend, or would create a cycle (this element is inside @p child).
			 */
			std::shared_ptr<IXmlElement> appendElement(const std::shared_ptr<IXmlElement>& child) override;

			/**
			 * @brief Detaches a direct child; the detached element stays valid and can be re-attached.
			 * @param child Child to detach. Ignored if it is not a direct child of this element.
			 */
			void removeChild(std::shared_ptr<IXmlElement> child) override;

			/**
			 * @brief Tells whether a descendant exists at a slash-separated path.
			 * @param path Child names separated by '/', for example "Person/Addresses/Address".
			 * @return true if the path resolves to an element.
			 */
			bool hasChild(const std::string& path) const override;

			/**
			 * @brief Returns the descendant at a slash-separated path.
			 * @param path Child names separated by '/'.
			 * @return The element, or nullptr if the path does not resolve.
			 */
			std::shared_ptr<IXmlElement> getChild(const std::string& path) override;

			/**
			 * @brief Returns the descendant at a slash-separated path (const overload).
			 * @param path Child names separated by '/'.
			 * @return The element, or nullptr if the path does not resolve.
			 */
			std::shared_ptr<IXmlElement> getChild(const std::string& path) const override;

		private:
			friend class TinyXml2Document;

			std::shared_ptr<detail::DocState> m_state; ///< Keeps the document alive.
			tinyxml2::XMLElement* m_node;              ///< The wrapped node, never null.
		};

		/**
		 * @class TinyXml2Document
		 * @ingroup xml
		 * @brief XML document backed by tinyxml2.
		 * @details
		 * Load replaces the content only when parsing succeeds; on failure the previous content is kept and
		 * lastError() describes the error. Elements created by the document but not yet attached are owned
		 * by it and released with it.
		 *
		 * @par Example
		 * @code
		 * auto doc = TK4CPP::XML::TinyXml2Document::create("People");
		 * doc->root()->appendChild("Person")->setAttribute("name", "Alice");
		 * std::string xml = doc->saveToString();
		 * @endcode
		 */
		class TK4CPP_XML_EXPORT TinyXml2Document final : public IXmlDocument
		{
		public:
			/**
			 * @brief Creates a document, optionally with a root element.
			 * @param rootName Name of the root element. An empty name creates a document with no root.
			 * @throws std::invalid_argument if @p rootName is not empty and not a valid XML name.
			 * @throws std::bad_alloc on allocation failure.
			 */
			explicit TinyXml2Document(const std::string& rootName = "");

			/**
			 * @brief Destroys the document; elements obtained from it remain valid until released.
			 */
			~TinyXml2Document() override;

			/**
			 * @brief Copying is disabled: the document owns its nodes.
			 */
			TinyXml2Document(const TinyXml2Document&) = delete;

			/**
			 * @brief Assignment is disabled: the document owns its nodes.
			 */
			TinyXml2Document& operator=(const TinyXml2Document&) = delete;

			/**
			 * @brief Creates a document in a shared pointer.
			 * @param rootName Name of the root element, see TinyXml2Document().
			 * @return The new document.
			 */
			static std::shared_ptr<TinyXml2Document> create(const std::string& rootName = "");

			/**
			 * @brief Loads a document from a file.
			 * @param path Path of the file; read as bytes and parsed as UTF-8.
			 * @return true on success; false if the file cannot be read or is not well-formed. The document is then unchanged and lastError() tells why.
			 */
			bool loadFromFile(const std::string& path) override;

			/**
			 * @brief Loads a document from a file (path overload).
			 * @param path Path of the file.
			 * @return true on success; see loadFromFile(const std::string&).
			 */
			bool loadFromFile(const std::filesystem::path& path) override;

			/**
			 * @brief Loads a document from a file (C string overload).
			 * @param path Path of the file; a null pointer is treated as an empty path.
			 * @return true on success; see loadFromFile(const std::string&).
			 */
			bool loadFromFile(const char* path);

			/**
			 * @brief Parses a document from a string.
			 * @param xmlContent The complete XML text.
			 * @return true on success; false if the text is empty, not well-formed or has no root element. The document is then unchanged and lastError() tells why.
			 */
			bool loadFromString(const std::string& xmlContent) override;

			/**
			 * @brief Returns the root element.
			 * @return The root, or nullptr if the document has none.
			 */
			std::shared_ptr<IXmlElement> root() const override;

			/**
			 * @brief Creates a detached element owned by this document.
			 * @param name Element name; invalid names give nullptr.
			 * @return The new element, which has no parent until it is appended.
			 */
			std::shared_ptr<IXmlElement> createElement(const std::string& name) override;

			/**
			 * @brief Serialises the document.
			 * @return The XML declaration followed by the root element, indented with two spaces per level.
			 *         Empty if the document has no root element.
			 */
			std::string saveToString() const override;

			/**
			 * @brief Copies an element, including its subtree, into this document.
			 * @param source Element to copy; it may belong to another document or implementation.
			 * @return A detached copy owned by this document, or nullptr if @p source is null or its name is invalid.
			 */
			std::shared_ptr<IXmlElement> importChild(const std::shared_ptr<IXmlElement>& source) override;

			/**
			 * @brief Returns the reason of the last failed load.
			 * @return The error text, or an empty string if the last load succeeded or none has been attempted.
			 */
			std::string lastError() const;

			/**
			 * @brief Sets the encoding name written in the XML declaration.
			 * @param encoding Encoding name. Use only UTF-8 compatible names, see the file description.
			 */
			void setEncoding(const std::string& encoding);

			/**
			 * @brief Sets the standalone flag written in the XML declaration.
			 * @param standalone true writes standalone="yes"; false omits the attribute.
			 */
			void setStandalone(bool standalone);

		private:
			/**
			 * @brief Parses data into a fresh state and replaces the current one only on success.
			 * @param data Pointer to the first byte of the input.
			 * @param size Number of bytes in @p data.
			 * @return true on success; on failure m_lastError describes the error.
			 */
			bool parse(const char* data, std::size_t size);

			std::shared_ptr<detail::DocState> m_state; ///< The tinyxml2 document and its detached nodes.
			std::string m_lastError;                   ///< Last load error.
		};
	}
}
