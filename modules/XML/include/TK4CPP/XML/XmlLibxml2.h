/**
 * @file XmlLibxml2.h
 * @brief libxml2 implementation of the TK4CPP XML interfaces.
 * @ingroup xml
 * @since 0.1.0
 *
 * @details
 * The classes in this file implement IXmlAttribute, IXmlElement and IXmlDocument on top of
 * <a href="https://gitlab.gnome.org/GNOME/libxml2">libxml2</a>. No libxml2 header is needed to use them:
 * the library is an implementation detail of the @c XML module.
 *
 * @par Ownership
 * Elements returned by a document keep the underlying libxml2 document alive, so they stay valid
 * even after the LibXml2Document object that produced them is destroyed or reloaded.
 * Elements created with LibXml2Document::createElement(), or detached with
 * LibXml2Element::removeChild(), are owned by their document until they are attached to the tree.
 *
 * After a successful reload, elements obtained earlier still refer to the previous libxml2 document; they cannot be attached to the new one.
 *
 * @par Thread safety
 * Distinct documents may be used from different threads. A single document, and all elements
 * obtained from it, must not be used concurrently without external synchronisation.
 *
 * @par Names
 * Element and attribute names are lexical XML names (QNames): an element parsed as
 * <tt>&lt;a:b&gt;</tt> is reported as <tt>a:b</tt>. Names that are not valid XML names are rejected: creating functions return nullptr (the constructor throws), and renaming or setting attributes ignores them.
 *
 * @par Security
 * Documents are parsed with XML_PARSE_NONET (no network access), without entity substitution (XML_PARSE_NOENT is not set) and without loading external DTDs (XML_PARSE_DTDLOAD is not set).
 * @warning The option set does not explicitly forbid opening local files referenced by external entities; this was not verified against libxml2 behaviour.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "TK4CPP/XML/Export.h"
#include "TK4CPP/XML/XML.h"

/// Forward declaration of the libxml2 node structure, so that libxml2 headers are not needed here.
struct _xmlNode;

namespace TK4CPP
{
	namespace XML
	{
		/// @cond INTERNAL
		namespace detail
		{
			/// @brief Shared state: the libxml2 document and the detached elements that it owns.
			struct DocState;
		}
		/// @endcond

		/**
		 * @class LibXml2Attribute
		 * @ingroup xml
		 * @brief An attribute (name/value pair) read from a LibXml2Element.
		 *
		 * The attribute is a snapshot taken when it was requested: later changes to the element
		 * are not reflected, and removing the attribute from the element does not invalidate it.
		 */
		class TK4CPP_XML_EXPORT LibXml2Attribute final : public IXmlAttribute
		{
		public:
			/**
			 * @brief Creates an attribute snapshot.
			 * @param name Attribute name.
			 * @param value Attribute value.
			 * @note Both strings are copied; the object holds no libxml2 reference.
			 */
			LibXml2Attribute(std::string name, std::string value);

			/**
			 * @brief Gets the attribute name.
			 * @return A copy of the name (lexical QName, for example "a:key").
			 */
			std::string name() const override;

			/**
			 * @brief Gets the attribute value.
			 * @return A copy of the value.
			 */
			std::string value() const override;

		private:
			std::string m_name;  ///< Attribute name.
			std::string m_value; ///< Attribute value.
		};

		/**
		 * @class LibXml2Element
		 * @ingroup xml
		 * @brief An XML element backed by a libxml2 node.
		 *
		 * Instances are created by LibXml2Document and by the element's own factory methods;
		 * the public constructor exists only so that they can be created with @c std::make_shared.
		 *
		 * @par Text content
		 * value() returns the concatenation of the element's direct text and CDATA children
		 * (child elements are not included); setValue() replaces those text children and keeps
		 * the child elements.
		 */
		class TK4CPP_XML_EXPORT LibXml2Element final : public IXmlElement
		{
		public:
			/// Brings the template setValue(T) overload of IXmlElement into scope.
			using IXmlElement::setValue;

			/// @cond INTERNAL
			/// @brief Wraps a node of a document; used by the factory methods, not by applications.
			/// @param state Shared ownership of the document that contains node.
			/// @param node The wrapped node; it must belong to state->doc and must not be null (not checked).
			LibXml2Element(std::shared_ptr<detail::DocState> state, _xmlNode* node);
			/// @endcond

			/**
			 * @brief Releases this wrapper; the libxml2 document is freed when its last holder is destroyed.
			 */
			~LibXml2Element() override;

			/**
			 * @brief Gets the element name (the lexical QName).
			 * @return The name, prefixed when the element has a namespace prefix.
			 */
			std::string name() const override;

			/** @brief Gets the text content of the element. @see LibXml2Element */
			std::string value() const override;

			/**
			 * @brief Renames the element.
			 * @param name The new name. Ignored if it is not a valid XML name.
			 * @warning Renaming keeps the namespace prefix of a prefixed element, so the result is prefix:name. Names with a colon are accepted as lexical names.
			 */
			void setName(const std::string& name) override;

			/**
			 * @brief Replaces the text content of the element.
			 * @note The new text node is placed before the first remaining child, so it precedes the child elements in document order.
			 * @warning The text is handled as a C string: bytes after a NUL character are dropped.
			 *
			 * @par Algorithm
			 * 1. Unlink and free every direct text and CDATA child.
			 * 2. If value is empty, stop.
			 * 3. Create a text node in the document and insert it before the first remaining child, or append it if there is none.
			 *
			 * @par Complexity
			 * O(c + t), where c is the number of child nodes scanned and t the number of text children removed.
			 */
			void setValue(const std::string& value) override;

			/** @brief Gets the parent element, or @c nullptr for the root and for detached elements. */
			std::shared_ptr<IXmlElement> parent() const override;

			/** @brief Gets the child elements in document order. */
			std::vector<std::shared_ptr<IXmlElement>> children() const override;

			/** @brief Gets all the attributes in document order. */
			std::vector<std::shared_ptr<IXmlAttribute>> attributes() const override;

			/**
			 * @brief Gets an attribute by name.
			 * @param name Attribute name (lexical QName).
			 * @return The attribute, or @c nullptr if it does not exist.
			 */
			std::shared_ptr<IXmlAttribute> attribute(const std::string& name) const override;

			/**
			 * @brief Sets an attribute, replacing it if it already exists.
			 * @param name Attribute name. Ignored if it is not a valid XML name.
			 * @param value Attribute value.
			 * @note Replaces the value of an existing attribute in place, keeping its position; otherwise the attribute is appended.
			 * @todo Verify how xmlSetProp() treats prefixed names such as "a:b"; this module does not check them against the in-scope namespaces.
			 */
			void setAttribute(const std::string& name, const std::string& value) override;

			/** @brief Removes an attribute. Does nothing if it does not exist. */
			void removeAttribute(const std::string& name) override;

			/**
			 * @brief Creates a new child element and appends it.
			 * @param name Name of the new element.
			 * @return The new element, or @c nullptr if @p name is not a valid XML name.
			 * @throws std::bad_alloc if libxml2 cannot allocate the node.
			 */
			std::shared_ptr<IXmlElement> appendChild(const std::string& name) override;

			/**
			 * @brief Appends an existing element as the last child.
			 * @param child An element of the same document (see LibXml2Document::createElement and
			 *        LibXml2Document::importChild). If it is already in the tree it is moved.
			 * @return @p child on success; @c nullptr if @p child belongs to another document, is
			 *         not a LibXml2Element, or is this element or one of its ancestors.
			 * @note Also rejects a child that belongs to an earlier load of this document, because it is held by the old document state.
			 *
			 * @par Algorithm
			 * 1. Reject with nullptr if child is not a LibXml2Element, is not in the same document state, or is not an element node.
			 * 2. Walk from this element up to the root; if child is on that path, reject with nullptr, because the append would create a cycle.
			 * 3. Unlink child from its current parent, if any, and remove it from the orphan set.
			 * 4. Append child with xmlAddChild(). On failure, register child as an orphan again and return nullptr.
			 * 5. Return child.
			 *
			 * @par Complexity
			 * \f$ O(d) \f$ for the ancestor walk, where d is the depth of this element. The append itself is constant time, because libxml2 keeps a pointer to the last child.
			 */
			std::shared_ptr<IXmlElement> appendElement(const std::shared_ptr<IXmlElement>& child) override;

			/**
			 * @brief Detaches a direct child from the tree.
			 * @param child The child to detach. Does nothing if it is not a child of this element.
			 * @details The detached element stays valid and can be appended again.
			 * @note Also does nothing when child belongs to another document state.
			 */
			void removeChild(std::shared_ptr<IXmlElement> child) override;

			/**
			 * @brief Tells whether a descendant exists at a path.
			 * @param path Slash-separated child names, e.g. <tt>"Person/Addresses/Address"</tt>.
			 * @return true if getChild(path) would return a non-null element.
			 */
			bool hasChild(const std::string& path) const override;

			/**
			 * @brief Finds a descendant by path, following the first matching child at each level.
			 * @param path Slash-separated child names, e.g. <tt>"Person/Addresses/Address"</tt>.
			 * @return The element, or @c nullptr if the path is empty, malformed or not found.
			 * @par Algorithm
			 * 1. If path is empty, return nullptr.
			 * 2. Set current to this element and begin to 0.
			 * 3. Find the next "/" at or after begin. The segment is the text up to it, or up to the end of path if there is none.
			 * 4. If the segment is empty (leading, trailing or doubled slash), return nullptr.
			 * 5. Set current to the first child element of current whose qualified name equals the segment. If there is none, return nullptr.
			 * 6. If there was no "/", return current. Otherwise set begin past the "/" and repeat from step 3.
			 *
			 * @par Complexity
			 * \f[ T = \sum_{i=1}^{k} c_i \f]
			 * where k is the number of segments of path and c_i is the number of child nodes scanned at segment i. Every comparison builds a std::string through qname().
			 */
			std::shared_ptr<IXmlElement> getChild(const std::string& path) override;

			/** @copydoc getChild(const std::string&) */
			std::shared_ptr<IXmlElement> getChild(const std::string& path) const override;

		private:
			friend class LibXml2Document;

			std::shared_ptr<detail::DocState> m_state; ///< Keeps the libxml2 document alive.
			_xmlNode* m_node;                          ///< The wrapped node, never null.
		};

		/**
		 * @class LibXml2Document
		 * @ingroup xml
		 * @brief An XML document backed by libxml2.
		 *
		 * @par Example
		 * @code
		 * auto doc  = TK4CPP::XML::LibXml2Document::create("People");
		 * auto root = doc->root();
		 * auto bob  = root->appendChild("Person");
		 * bob->setAttribute("name", "Bob");
		 * bob->appendChild("Age")->setValue(40);
		 * std::string xml = doc->saveToString();
		 * @endcode
		 */
		class TK4CPP_XML_EXPORT LibXml2Document final : public IXmlDocument
		{
		public:
			/**
			 * @brief Creates a document.
			 * @param rootName Name of the root element; if empty the document has no root until a
			 *        document is loaded.
			 * @throws std::invalid_argument if @p rootName is not empty and not a valid XML name.
			 * @throws std::bad_alloc if libxml2 runs out of memory.
			 * @note The constructor does not parse any input; use loadFromFile() or loadFromString() to fill the document.
			 */
			explicit LibXml2Document(const std::string& rootName = "");

			/**
			 * @brief Releases this handle; the libxml2 document is freed when no element refers to it either.
			 */
			~LibXml2Document() override;

			/**
			 * @brief Not copyable: the object owns a libxml2 document.
			 */
			LibXml2Document(const LibXml2Document&) = delete;
			/**
			 * @brief Not assignable; see the copy constructor.
			 */
			LibXml2Document& operator=(const LibXml2Document&) = delete;

			/**
			 * @brief Factory returning a shared pointer.
			 * @param rootName Name of the root element, see LibXml2Document().
			 * @return The new document.
			 * @note Equivalent to std::make_shared<LibXml2Document>(rootName).
			 */
			static std::shared_ptr<LibXml2Document> create(const std::string& rootName = "");

			/**
			 * @brief Parses a file, replacing the content of the document on success.
			 * @param path Path of the XML file.
			 * @return true on success; false if the file cannot be read or is not well-formed XML,
			 *         in which case the document is left unchanged and lastError() tells why.
			 * @note Forwards to the filesystem-path overload.
			 */
			bool loadFromFile(const std::string& path) override;

			/**
			 * @brief Parses a file, replacing the content of the document on success.
			 * @param path Path of the XML file.
			 * @return true on success; false if the file cannot be opened or read, or is not well-formed XML. The document is then unchanged and lastError() tells why.
			 * @throws std::bad_alloc if the file content cannot be allocated.
			 *
			 * @par Algorithm
			 * 1. Open the file in binary mode; on failure set lastError to "cannot open file" and return false.
			 * 2. Read the whole file into a std::string; on a stream error set lastError to "cannot read file" and return false.
			 * 3. Call parse() with the content and the generic form of path as the base URL.
			 *
			 * @par Complexity
			 * \f$ O(n) \f$ in the file size n; the parser makes one pass over the input (not measured). The content is held twice: as a std::string and as the libxml2 tree.
			 */
			bool loadFromFile(const std::filesystem::path& path) override;

			/** @copydoc loadFromFile(const std::string&) */
			bool loadFromFile(const char* path);

			/**
			 * @brief Parses a string, replacing the content of the document on success.
			 * @param xmlContent The XML text.
			 * @return true on success; false if it is not well-formed XML, in which case the
			 *         document is left unchanged and lastError() tells why.
			 * @par Algorithm
			 * 1. Call parse() with the bytes of xmlContent and an empty base URL.
			 * 2. parse() clears lastError first; on success it replaces the document state, on failure it keeps the previous state.
			 *
			 * @par Complexity
			 * \f$ O(n) \f$ in the length n of xmlContent (see loadFromFile()).
			 */
			bool loadFromString(const std::string& xmlContent) override;

			/** @brief Gets the root element, or @c nullptr if the document has none. */
			std::shared_ptr<IXmlElement> root() const override;

			/**
			 * @brief Creates a detached element owned by this document.
			 * @param name Element name.
			 * @return The element (attach it with IXmlElement::appendElement), or @c nullptr if
			 *         @p name is not a valid XML name.
			 * @note The element is owned by the document until it is attached with IXmlElement::appendElement().
			 */
			std::shared_ptr<IXmlElement> createElement(const std::string& name) override;

			/**
			 * @brief Serialises the document, with indentation.
			 * @return The XML text including the XML declaration, or an empty string if the
			 *         document has no root. The declaration uses the encoding set with
			 *         setEncoding() and the standalone flag set with setStandalone().
			 * @note The call sets the standalone flag of the libxml2 document on every call, so it is not free of side effects.
			 *
			 * @par Algorithm
			 * 1. If the document has no root element, return an empty string.
			 * 2. Store the standalone flag in the libxml2 document: 1 for true, -1 for false (-1 is libxml2 value for no declaration).
			 * 3. Dump the document with xmlDocDumpFormatMemoryEnc(), indentation on, using the configured encoding.
			 * 4. If libxml2 returns no buffer, return an empty string; otherwise copy the bytes into a std::string and free the buffer.
			 *
			 * @par Complexity
			 * \f$ O(N) \f$ in the number of nodes and attributes N of the document, plus the output size.
			 */
			std::string saveToString() const override;

			/**
			 * @brief Deep-copies an element, possibly from another document, into this document.
			 * @param source The element to copy; any IXmlElement implementation is accepted.
			 * @return The detached copy (attach it with IXmlElement::appendElement), or
			 *         @c nullptr if @p source is null. Copies from another LibXml2Document keep all
			 *         content; copies from other implementations keep names, attributes and the
			 *         text returned by IXmlElement::value(), stored as one text node before the copied children.
			 * @throws std::bad_alloc if libxml2 cannot allocate the copy.
			 * @warning The generic path does not check the results of xmlSetProp() and xmlAddChild(). If std::bad_alloc is thrown part-way, the nodes already built are not freed.
			 *
			 * @par Algorithm
			 * 1. Native source (a LibXml2Element): call xmlDocCopyNode() with a recursive copy into this document, register the copy as an orphan and return it.
			 * 2. Foreign source: return nullptr if its name is not a valid XML name. Otherwise build the copy recursively: create the element, copy each attribute, add one text node holding value(), then copy each child from children().
			 * 3. Register the root of the foreign copy as an orphan and return it.
			 *
			 * @par Complexity
			 * \f$ O(s) \f$ for a subtree of s nodes. The foreign path also makes one virtual call per attribute, text and child.
			 */
			std::shared_ptr<IXmlElement> importChild(const std::shared_ptr<IXmlElement>& source) override;

			/** @brief Gets the reason why the last load failed (empty if it succeeded). */
			std::string lastError() const;

			/**
			 * @brief Sets the encoding written by saveToString().
			 * @param encoding An encoding name known to libxml2, e.g. "UTF-8" or "ISO-8859-1".
			 * @warning The name is not checked. If libxml2 cannot use it, saveToString() may return an empty string; this was not tested.
			 */
			void setEncoding(const std::string& encoding);

			/** @brief Sets the standalone flag: true writes <tt>standalone="yes"</tt>, false omits the attribute. */
			void setStandalone(bool standalone);

		private:
			/**
			 * @brief Parses a buffer and, on success, replaces the document state.
			 * @param data Pointer to the first byte of the XML text.
			 * @param size Number of bytes in data.
			 * @param url Base URL for relative references; empty for none.
			 * @return true on success. On failure lastError() describes the error and the document state is kept.
			 * @pre data points to size readable bytes (not checked).
			 * @post On success the document holds the parsed tree and lastError() is empty; on failure the document is unchanged.
			 * @note Only well-formedness is checked; no DTD or schema validation is performed.
			 * @warning The option set does not explicitly forbid opening local files referenced by external entities; this was not verified against libxml2 behaviour.
			 *
			 * @par Algorithm
			 * 1. Call ensureInit() and clear lastError.
			 * 2. If size exceeds INT_MAX, set lastError to "document too large" and return false.
			 * 3. Create a parser context; on failure set lastError to "out of memory" and return false.
			 * 4. Parse the buffer with xmlCtxtReadMemory() and the options XML_PARSE_NONET, XML_PARSE_NOBLANKS, XML_PARSE_NOERROR and XML_PARSE_NOWARNING.
			 * 5. If parsing fails, copy the last libxml2 error as "line N: message" without trailing newlines, free the context and return false.
			 * 6. Otherwise free the context, wrap the new libxml2 document in a fresh DocState and assign it to m_state. The previous state is released, but elements that still hold it stay valid.
			 * 7. Return true.
			 *
			 * @par Complexity
			 * \f$ O(n) \f$ expected in the size n of the buffer (parser-dependent, not measured).
			 */
			bool parse(const char* data, std::size_t size, const std::string& url);

			std::shared_ptr<detail::DocState> m_state; ///< The libxml2 document and its detached nodes.
			std::string m_lastError;                   ///< Last parse error.
		};
	}
}
