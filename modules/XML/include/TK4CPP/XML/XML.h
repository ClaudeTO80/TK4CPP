#pragma once

#include <concepts>
#include <filesystem>
#include <list>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "TK4CPP/Utility/FileHandler.h"
#include "TK4CPP/Utility/FolderHandler.hpp"
#include "TK4CPP/XML/Export.h"

/******************************************************************************
@file XML.h
@ingroup xml
@addtogroup xml XML Utilities
@brief Provides tools for managing XML documents.
The XML group contains interfaces and utilities for working with XML data.
It offers abstractions for XML attributes, elements, and documents, enabling
reading, writing, traversing, and modifying XML structures in a flexible way.
Typical usage includes loading XML files, accessing and editing elements and attributes,
and saving changes back to disk or memory.
The main interfaces provided are:
    - IXmlAttribute: Represents an XML attribute (name-value pair). See: https://www.w3schools.com/xml/xml_attributes.asp
    - IXmlElement: Represents an XML element, supporting hierarchical structure, attributes, and text content. See: https://www.w3schools.com/xml/xml_elements.asp
    - IXmlDocument: Represents an entire XML document, supporting loading, saving, and manipulation. See: https://www.w3schools.com/xml/xml_dom.asp
    - These interfaces are designed for extensibility and can be implemented using various XML libraries.

         * IXmlDocument serializes to a string through saveToString(); file output is provided by XMLManager::saveToFile().
They support common XML operations such as parsing, editing, and serialization.
@par Example

 @code
 // Example: Address Book XML structure using the provided interfaces
 // Root element: People
 // Each person: Person
 // Each person has Addresses, with Address elements of type "house" and "work"

 auto doc = TK4CPP::XML::LibXml2Document::create("People");
 auto root = doc->root();

 // Add first person
 auto person1 = root->appendChild("Person");
 person1->setAttribute("name", "Alice");
 person1->setAttribute("age", "30");

 auto addresses1 = person1->appendChild("Addresses");
 auto house1 = addresses1->appendChild("Address");
 house1->setAttribute("type", "house");
 house1->setValue("123 Main St, Springfield");

 auto work1 = addresses1->appendChild("Address");
 work1->setAttribute("type", "work");
 work1->setValue("456 Corporate Ave, Springfield");

 // Add second person
 auto person2 = root->appendChild("Person");
 person2->setAttribute("name", "Bob");
 person2->setAttribute("age", "40");

 auto addresses2 = person2->appendChild("Addresses");
 auto house2 = addresses2->appendChild("Address");
 house2->setAttribute("type", "house");
 house2->setValue("789 Elm St, Shelbyville");

 auto work2 = addresses2->appendChild("Address");
 work2->setAttribute("type", "work");
 work2->setValue("1010 Business Rd, Shelbyville");

 TK4CPP::XML::XMLManager::saveToFile(doc, "addressbook.xml");
 @endcode


For more information about XML, see:
W3C XML Specification: https://www.w3.org/TR/xml/
XML Tutorials: https://www.w3schools.com/xml/
@{ ***************************************************************************/
 
namespace TK4CPP
{
	/**
	 * @namespace TK4CPP::XML
	 * @brief Abstract XML interfaces, the libxml2 backend and the XMLManager factory.
	 */
	namespace XML
	{
        /**
         * @class IXmlAttribute
         * @ingroup xml
         * @brief Interface for representing an XML attribute.
         *
         * The IXmlAttribute interface provides an abstraction for an attribute in an XML element.
         * An XML attribute is a name-value pair associated with an element, used to store metadata or additional information.
         *
         * Typical usage involves accessing the attribute's name and value, for example when parsing or serializing XML documents.
         *
         * @see https://www.w3schools.com/xml/xml_attributes.asp
         * @see https://www.xml.com/pub/a/2003/02/12/examples.html
         *
         * @par Example
         * @code
         * std::shared_ptr<IXmlAttribute> attr = element->attribute("id");
         * if (attr) {
         *     std::cout << "Attribute name: " << attr->name() << std::endl;
         *     std::cout << "Attribute value: " << attr->value() << std::endl;
         * }
         * @endcode
         *
         * @note This is an abstract interface; concrete implementations must provide the actual storage and logic.
         *
         * @author tk4cpp contributors
         * @date 2024
         */
        class TK4CPP_XML_EXPORT IXmlAttribute {
        public:
            /**
             * @brief Virtual destructor.
             */
            virtual ~IXmlAttribute() = default;
            /**
             * @brief Returns the name of the attribute.
             * @return Attribute name as a string.
             */
            virtual std::string name() const = 0;
            /**
             * @brief Returns the value of the attribute.
             * @return Attribute value as a string.
             */
            virtual std::string value() const = 0;
        };


        /**
         * @class IXmlElement
         * @ingroup xml
         * @brief Interface for representing an XML element.
         *
         * Provides an abstraction for an XML element, which can contain a name, value (text), attributes, and children.
         * Allows reading and modifying the name and value, managing attributes and children, and navigating the XML tree.
         *
         * @see https://www.w3schools.com/xml/xml_elements.asp
         *
         * @par Example
         * @code
         * std::shared_ptr<IXmlElement> root = doc->root();
         * root->setName("RootElement");
         * root->setAttribute("version", "1.0");
         * auto child = root->appendChild("ChildElement");
         * child->setValue("Some text");
         * @endcode
         *
         * @note Abstract interface; concrete implementations must provide the actual logic.
         */
        class TK4CPP_XML_EXPORT IXmlElement {
        public:
            /**
             * @brief Virtual destructor.
             */
            virtual ~IXmlElement() = default;

            /**
             * @brief Returns the name of the element.
             * @return Name as a string.
             */
            virtual std::string name() const = 0;

            /**
             * @brief Returns the value (text content) of the element.
             * @return Value as a string.
             * @note The interface does not fix which text is returned. The libxml2 backend returns the concatenated direct text and CDATA children, without child elements (see LibXml2Element::value()).
             */
            virtual std::string value() const = 0;

            /**
             * @brief Sets the name of the element.
             * @param name New name.
             * @note The libxml2 backend ignores names that are not valid XML names.
             */
            virtual void setName(const std::string& name) = 0;

            /**
             * @brief Sets the value (text content) of the element.
             * @param value New value.
             * @note The libxml2 backend keeps child elements and replaces only the text content.
             */
            virtual void setValue(const std::string& value) = 0;

            /**
             * @brief Sets the value of the element using a type convertible to string via std::to_string.
             *
             * This template method allows setting the element's value using any type T that is convertible to std::string
             * via std::to_string. It is enabled only for types where std::to_string(T) is valid, such as standard numeric types.
             *
             * @tparam T Type convertible to std::string using std::to_string.
             * @param value The value to set.
             * @see https://en.cppreference.com/w/cpp/string/basic_string/to_string
             * @since 0.1.0.0
             */
            template<typename T>
            typename std::enable_if_t<
                std::is_convertible_v<decltype(std::to_string(std::declval<T>())), std::string>
            >
                setValue(T value) { setValue(std::to_string(value)); }

            /**
             * @brief Returns the parent of the element, or nullptr if it does not exist.
             * @return shared_ptr to the parent element, or nullptr for the root and for a detached element.
             * @note The libxml2 backend returns nullptr when the element has no parent element (root or detached).
             */
            virtual std::shared_ptr<IXmlElement> parent() const = 0;

            /**
             * @brief Returns the children of the element.
             * @return Vector of shared_ptr to children.
             */
            virtual std::vector<std::shared_ptr<IXmlElement>> children() const = 0;

            /**
             * @brief Returns all attributes of the element.
             * @return Vector of shared_ptr to attributes.
             */
            virtual std::vector<std::shared_ptr<IXmlAttribute>> attributes() const = 0;

            /**
             * @brief Returns a specific attribute by name.
             * @param name Name of the attribute.
             * @return shared_ptr to the attribute, or nullptr if not found.
             */
            virtual std::shared_ptr<IXmlAttribute> attribute(const std::string& name) const = 0;

            /**
             * @brief Sets or updates an attribute.
             * @param name Name.
             * @param value Value.
             * @note The libxml2 backend replaces the value of an existing attribute in place, keeping its position, and ignores invalid names.
             */
            virtual void setAttribute(const std::string& name, const std::string& value) = 0;

            /**
             * @brief Removes an attribute by name.
             * @param name Name of the attribute to remove.
             */
            virtual void removeAttribute(const std::string& name) = 0;

            /**
             * @brief Adds a new child with the specified name.
             * @param name Name of the child.
             * @return shared_ptr to the new child.
             * @note The libxml2 backend returns nullptr if name is not a valid XML name.
             */
            virtual std::shared_ptr<IXmlElement> appendChild(const std::string& name) = 0;

            /**
             * @brief Appends a child element to this element.
             *
             * Adds the specified child element to the list of children of this element.
             * The child element must be a valid IXmlElement instance.
             *
             * @param child The child element to append.
             * @return A shared pointer to the appended child element.
             *
             * @see https://www.w3schools.com/xml/xml_elements.asp
             * @since 0.1.0.0
             * @note The libxml2 backend returns nullptr when the child is rejected (see LibXml2Element::appendElement() for the conditions). A child already in the tree is moved.
             */
            virtual std::shared_ptr<IXmlElement> appendElement(const std::shared_ptr<IXmlElement>& child) = 0;

            /**
             * @brief Removes a child.
             * @param child shared_ptr to the child to remove.
             * @note The libxml2 backend detaches the child, which stays valid and can be appended again. It does nothing if child is not a direct child.
             */
            virtual void removeChild(std::shared_ptr<IXmlElement> child) = 0;

			/**
			 * @brief Tells whether a descendant exists at a path of child element names.
			 * @param path Slash-separated child names, for example "Person/Addresses/Address".
			 * @return true if getChild() finds an element at path, false otherwise.
			 * @see getChild
			 */
			virtual bool hasChild(const std::string& path) const = 0;

            /**
             * @brief Finds a descendant by a slash-separated path of child element names.
             * @param path Slash-separated child names, for example "Person/Addresses/Address".
             * @return shared_ptr to the element, or nullptr if the path is empty, malformed or not found.
             * @note Each segment selects the first child element with that name. The path is not an XPath expression.
             */
            virtual std::shared_ptr<IXmlElement> getChild(const std::string& path) = 0;

            /**
             * @brief Finds a descendant by a slash-separated path of child element names (const overload).
             * @param path Slash-separated child names, for example "Person/Addresses/Address".
             * @return shared_ptr to the element, or nullptr if the path is empty, malformed or not found.
             * @note Each segment selects the first child element with that name. The path is not an XPath expression.
             */
            virtual std::shared_ptr<IXmlElement> getChild(const std::string& path) const = 0;

        };


        /**
         * @class IXmlDocument
         * @ingroup xml
         * @brief Interface for representing an XML document.
         *
         * The IXmlDocument interface provides an abstraction for an entire XML document.
         * It supports loading XML data from files or strings, accessing and manipulating the root element,
         * creating new elements, serializing the document to a string (file output is provided by XMLManager::saveToFile()), and importing elements from other documents.
         *
         * This interface is designed to facilitate the management of XML documents in a flexible and extensible way.
         * It is suitable for parsing, editing, and generating XML data, and can be implemented using various XML libraries.
         *
         * @see https://www.w3schools.com/xml/xml_dom.asp
         * @see https://www.xml.com/pub/a/2003/02/12/examples.html
         * @see https://www.w3.org/TR/xml/
         *
         * @par Example
         * @code
         * std::shared_ptr<IXmlDocument> doc = ...;
         * if (doc->loadFromFile("data.xml")) {
         *     auto root = doc->root();
         *     root->setName("Root");
         *     auto child = doc->createElement("Child");
         *     root->appendElement(child);
         *     TK4CPP::XML::XMLManager::saveToFile(doc, "output.xml");
         * }
         * @endcode
         *
         * @note This is an abstract interface; concrete implementations must provide the actual storage and logic.
         * @note The encoding and standalone properties are protected members for implementations; LibXml2Document exposes them through setEncoding() and setStandalone().
         * @since 0.1.0.0
         */
        class TK4CPP_XML_EXPORT IXmlDocument {
        public:
            /**
             * @brief Virtual destructor.
             */
            virtual ~IXmlDocument() = default;

            /**
             * @brief Loads the XML document from a file.
             * @param path Path to the XML file.
             * @return True if loading succeeds, false otherwise.
             * @note The libxml2 backend leaves the document unchanged when loading fails; LibXml2Document::lastError() gives the reason.
             */
            virtual bool loadFromFile(const std::string& path) = 0;

            /**
             * @brief Loads the XML document from a file given as a filesystem path.
             * @param path Path to the XML file.
             * @return True if loading succeeds, false otherwise.
             */
            virtual bool loadFromFile(const std::filesystem::path& path) = 0;
            /**
             * @brief Loads the XML document from a string.
             * @param xmlContent XML content as a string.
             * @return True if loading succeeds, false otherwise.
             * @note The libxml2 backend leaves the document unchanged when parsing fails.
             */
            virtual bool loadFromString(const std::string& xmlContent) = 0;

            /**
             * @brief Gets the root element of the document.
             * @return Shared pointer to the root element.
             * @note Returns nullptr when the document has no root element.
             */
            virtual std::shared_ptr<IXmlElement> root() const = 0;

            /**
             * @brief Creates a new element with the given name.
             * @param name Name of the new element.
             * @return Shared pointer to the newly created element.
             * @note The new element is detached; attach it with IXmlElement::appendElement(). The libxml2 backend returns nullptr for an invalid name.
             */
            virtual std::shared_ptr<IXmlElement> createElement(const std::string& name) = 0;

            ///**
            // * @brief Saves the XML document to a file.
            // * @param path Path to the output file.
            // * @return True if saving succeeds, false otherwise.
            // */
            //virtual bool saveToFile(const std::string& path) const = 0;

            /**
             * @brief Serializes the XML document to a string.
             * @return XML content as a string.
             * @note The libxml2 backend returns an empty string when the document has no root element.
             */
            virtual std::string saveToString() const = 0;

            /**
             * @brief Imports a child element from another document.
             * @param source Shared pointer to the source element.
             * @return Shared pointer to the imported element.
             * @note The copy is detached; attach it with IXmlElement::appendElement(). The libxml2 backend returns nullptr when source is null.
             */
            virtual std::shared_ptr<IXmlElement> importChild(
                const std::shared_ptr<IXmlElement>& source) = 0;

        protected:
            /**
             * @brief Encoding used for the document (default: UTF-8).
             * @note Written into the XML declaration when the document is serialized. LibXml2Document::setEncoding() changes it.
             */
            std::string m_encoding{ "UTF-8" };

            /**
             * @brief Indicates if the document is standalone (default: true).
             * @note LibXml2Document::setStandalone() changes it. In the libxml2 backend true writes standalone="yes" and false omits the attribute.
             */
            bool m_standalone{ true };
        };


        /// @brief Concept to check if a type is derived from IXmlDocument.
        /// @ingroup xml
        /// @since 0.1.0.0
        ///
        /// This concept is satisfied if the given type T is derived from IXmlDocument.
        /// It is useful for constraining template parameters to only accept valid XML document types.
        ///
        /// @see IXmlDocument
        /// @code
        /// static_assert(isXmlDocument<MyXmlDocument>);
        /// @endcode
        template<typename T>
        concept isXmlDocument = std::is_base_of_v<IXmlDocument, T>;

        /**
         * @brief Concept satisfied by a pointer-like type whose element_type is IXmlDocument or a class derived from it.
         * @ingroup xml
         * @since 0.1.0.0
         *
         * The concept inspects only the nested element_type member, so it holds for std::shared_ptr<IXmlDocument>
         * std::shared_ptr<T> with T derived from IXmlDocument, and for any other type with the same member.
         *
         * @see IXmlDocument
         * @code
         * static_assert(isXmlDocumentPtr<std::shared_ptr<IXmlDocument>>);
         * static_assert(isXmlDocumentPtr<std::shared_ptr<MyXmlDocument>>);
         * @endcode
         */
        template<typename Ptr>
        concept isXmlDocumentPtr =
            requires {
            typename Ptr::element_type;
        } &&
            (std::is_base_of_v<IXmlDocument, typename Ptr::element_type> ||
                std::is_same_v<IXmlDocument, typename Ptr::element_type>);

        /// @class XMLManager
        /// @ingroup xml
        /// @brief Utility class for creating XML document instances.
        /// @since 0.1.0.0
        ///
        /// The XMLManager class provides static factory methods for creating XML document objects.
        /// It uses concepts to ensure that only types derived from IXmlDocument can be instantiated.
        /// This helps enforce type safety and consistency when working with custom XML document implementations.
        ///
        /// @see IXmlDocument
        /// @see isXmlDocument
        ///
        /// @par Example
        /// @code
        /// // Assuming MyXmlDocument implements IXmlDocument and has a constructor taking a root name:
        /// auto doc = XMLManager::create<MyXmlDocument>("Root");
        /// @endcode
        class XMLManager
        {
        public:
            /**
             * @brief Creates a new XML document of the specified type with the given root element name.
             * @tparam T Type of the XML document, must satisfy isXmlDocument.
             * @param rootName Name of the root element for the new document.
             * @return Shared pointer to the created IXmlDocument instance.
             *
             * @see IXmlDocument
             * @see isXmlDocument
             * @link https://www.w3schools.com/xml/xml_dom.asp XML DOM Reference @endlink
             *
             * @par Example
             * @code
             * auto doc = XMLManager::create<MyXmlDocument>("RootElement");
             * @endcode
             * @pre T::create(const std::string&) must exist and return a value convertible to std::shared_ptr<IXmlDocument>.
             * @throws Exceptions thrown by T::create() propagate unchanged.
             */
            template<isXmlDocument T>
            static std::shared_ptr<IXmlDocument> create(const std::string& rootName)
            {
                // T::create(rootName) is called, so T must provide that static factory.
                return T::create(rootName);
            }

            /// @brief Serializes the XML document to a string.
            /// @ingroup xml
            /// @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
            /// @param doc The XML document to serialize (shared pointer).
            /// @return The XML content as a string.
            /// @since 0.1.0.0
            ///
            /// This method calls the @ref IXmlDocument::saveToString() function on the provided document pointer,
            /// returning the XML representation as a string. It is useful for exporting or logging XML data,
            /// or for further processing in memory.
            ///
            /// @see IXmlDocument::saveToString()
            /// @see https://www.w3schools.com/xml/xml_dom.asp XML DOM Reference
            /// @pre doc must not be null; it is dereferenced without a check.
            template<isXmlDocumentPtr T>
            static std::string saveToString(T doc)
            {
                return doc->saveToString();
            }

            //! @brief Saves the XML document to a file, handling parent directory creation as needed.
            //!
            //! This overload allows fine-grained control over the parent directory creation behavior.  
            //! If the parent directory of the target file does not exist, it can be created automatically
            //! (including the full directory tree) if @p createParent is true. If @p createParent is false
            //! and the parent directory does not exist, the function will fail and return false.
            //!
            //! The function uses TK4CPP::Utility::FileHandler for directory and file operations, ensuring
            //! consistent file handling and error management across platforms.
            //!
            //! @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
            //! @param doc The XML document to save (shared pointer).
            //! @param filename The target file path where the XML will be saved.
            //! @param bh The write behavior (see @ref TK4CPP::Utility::FileHandler::WriteBehavior).
            //! @param createParent If true, creates the parent directory (and all necessary ancestors) if it does not exist.
            //! @return True if the document was saved successfully, false otherwise.
            //!
            //! @see IXmlDocument
            //! @see TK4CPP::Utility::FileHandler
            //! @see TK4CPP::Utility::FileHandler::WriteBehavior
            //! @since 0.1.0.0
            //!
            //! @par Example
            //! @code
            //! auto doc = std::make_shared<MyXmlDocument>();
            //! // ... populate doc ...
            //! bool ok = XMLManager::saveToFile(doc, "output/data.xml", TK4CPP::Utility::FileHandler::WriteBehavior::Overwrite, true);
            //! if (ok) {
            //!     std::cout << "XML saved successfully." << std::endl;
            //! } else {
            //!     std::cerr << "Failed to save XML." << std::endl;
            //! }
            //! @endcode
            //!
            //! @link https://www.w3schools.com/xml/xml_dom.asp XML DOM Reference @endlink
            //! @link https://en.cppreference.com/w/cpp/filesystem/path C++ std::filesystem::path @endlink
            //! @pre doc must not be null; saveToString() dereferences it.
            //! @note If the parent directory is missing and createParent is false, nothing is written and false is returned.
            //! @warning WriteBehavior::Skip on an existing file makes the call return false, because writeStringToFile() then returns an empty path.
            template<isXmlDocumentPtr T>
            static bool saveToFile(
                T doc,
                const std::string& filename,
                TK4CPP::Utility::FileHandler::WriteBehavior bh,
                bool createParent)
            {
                std::string str = saveToString(doc);
                std::filesystem::path path(filename);

                // Check if parent directory is defined
                if (path.has_parent_path()) {
                    auto parent = path.parent_path();
                    // If parent directory does not exist
                    if (!TK4CPP::Utility::FileHandler::exists(parent.string())) {
                        if (!createParent)
                            return false;
                        // Create full directory tree if requested
                        if (!TK4CPP::Utility::FolderHandler{}.create(parent)) {
                            // Failed to create directory
                            return false;
                        }
                    }
                }
                return !TK4CPP::Utility::FileHandler::writeStringToFile(filename,str, bh).empty();
            }

            /**
             * @brief Saves the XML document to a file, creating parent directories if needed.
             *
             * This overload saves the XML document to the specified file, using the given write behavior.
             * Parent directories will be created automatically if they do not exist.
             *
             * @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
             * @param doc The XML document to save (shared pointer).
             * @param filename The target file path where the XML will be saved.
             * @param bh The write behavior (see @ref TK4CPP::Utility::FileHandler::WriteBehavior).
             * @return True if the document was saved successfully, false otherwise.
             * @see saveToFile(T, const std::string&, TK4CPP::Utility::FileHandler::WriteBehavior, bool)
             * @since 0.1.0.0
             * @pre doc must not be null.
             */
            template<isXmlDocumentPtr T>
            static bool saveToFile(T doc, const std::string& filename, TK4CPP::Utility::FileHandler::WriteBehavior bh)
            {
                return saveToFile(doc, filename, bh, true);
            }

            /**
             * @brief Saves the XML document to a file, overwriting if it exists.
             *
             * This overload saves the XML document to the specified file, overwriting any existing file.
             * Parent directories will be created automatically if they do not exist.
             *
             * @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
             * @param doc The XML document to save (shared pointer).
             * @param filename The target file path where the XML will be saved.
             * @return True if the document was saved successfully, false otherwise.
             * @see saveToFile(T, const std::string&, TK4CPP::Utility::FileHandler::WriteBehavior, bool)
             * @since 0.1.0.0
             * @pre doc must not be null.
             */
            template<isXmlDocumentPtr T>
            static bool saveToFile(T doc, const std::string& filename)
            {
                return saveToFile(doc, filename, TK4CPP::Utility::FileHandler::WriteBehavior::Overwrite);
            }

            ///**
            // * @brief Saves the XML document to a file, overwriting if it exists.
            // *
            // * This overload saves the XML document to the specified file, overwriting any existing file.
            // * The parent directories will be created automatically if they do not exist, depending on the @p createParent flag.
            // *
            // * @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
            // * @param doc The XML document to save (shared pointer).
            // * @param filename The target file path where the XML will be saved.
            // * @param createParent If true, creates the parent directory (and all necessary ancestors) if it does not exist.
            // * @return True if the document was saved successfully, false otherwise.
            // * @see saveToFile(T, const std::string&, TK4CPP::Utility::FileHandler::WriteBehavior, bool)
            // * @since 0.1.0.0
            // */
            /**
             * @brief Saves the XML document to a file with the Overwrite behaviour, creating missing parent directories only when createParent is true.
             * @tparam T Type of the XML document pointer, must satisfy @ref isXmlDocumentPtr.
             * @param doc The XML document to save (shared pointer).
             * @param filename The target file path where the XML will be saved.
             * @param createParent If true, creates missing parent directories; if false, fails when the parent is missing.
             * @pre doc must not be null.
             * @return True if the document was saved successfully, false otherwise.
             */
            template<isXmlDocumentPtr T>
            static bool saveToFile(T doc, const std::string& filename, bool createParent)
            {
                return saveToFile(doc, filename, TK4CPP::Utility::FileHandler::WriteBehavior::Overwrite, createParent);
            }

            /// @brief Loads an XML document from a file.
            /// @ingroup xml
            /// @tparam T Type of the XML document, must satisfy @ref isXmlDocument.
            /// @param filename Path to the XML file.
            /// @return Shared pointer to the loaded XML document instance.
            /// @details
            /// Reads the XML content from the specified file using @ref TK4CPP::Utility::FileHandler::readStringFromFile,
            /// then parses it by calling @ref loadFromString. The document type T must implement a static create() method.
            /// If the file is empty or cannot be read, an empty document is returned.
            /// @see loadFromString
            /// @see TK4CPP::Utility::FileHandler
            /// @link https://www.w3schools.com/xml/xml_dom.asp XML DOM Reference @endlink
            /// @since 0.1.0.0
            /// @warning An empty file and an unreadable file are indistinguishable: TK4CPP::Utility::FileHandler::readStringFromFile() returns an empty string for both, so an empty document is returned.
            /// @warning Parse errors are not reported: the result of loadFromString() is discarded, so the returned document has no root element. Use the LibXml2Document methods and lastError() to get the reason.
            template<isXmlDocument T>
            static std::shared_ptr<T> loadFromFile(const std::filesystem::path& filename)
            {
                return loadFromString<T>(TK4CPP::Utility::FileHandler::readStringFromFile(filename.string()));
            }

            /// @brief Loads an XML document from a string.
            /// @ingroup xml
            /// @tparam T Type of the XML document, must satisfy @ref isXmlDocument.
            /// @param content XML content as a string.
            /// @return Shared pointer to the loaded XML document instance.
            /// @details
            /// Creates a new document of type T using T::create(). If the content is not empty,
            /// it is parsed using the document's loadFromString method. Returns the document instance,
            /// which may be empty if parsing fails.
            /// @see IXmlDocument::loadFromString
            /// @link https://www.w3schools.com/xml/xml_dom.asp XML DOM Reference @endlink
            /// @since 0.1.0.0
            /// @note The parser is called only when content is not empty.
            /// @warning Parse errors are not reported: a document that is not well-formed is returned without a root element.
            template<isXmlDocument T>
            static std::shared_ptr<T> loadFromString(const std::string& content)
            {
                std::shared_ptr<T> doc = T::create();
                if (!content.empty())
                    doc->loadFromString(content);

                return doc;
            }
        };
	}
}

/* @} */
