/**
 * @file doc.h
 * @brief Group overview and developer manual for the XML module.
 * @defgroup xml XML Utilities
 * @ingroup tk4cpp
 * @brief Utilities for working with XML files and data.
 *
 * This group contains the XML module: abstract interfaces for attributes, elements and documents
 * (IXmlAttribute, IXmlElement, IXmlDocument), the XMLManager factory, and a libxml2 backend
 * (LibXml2Attribute, LibXml2Element, LibXml2Document). The module is built as TK4CPP::XML.
 * The backend is an implementation detail: applications need no libxml2 header.
 *
 * @section xml_features_sec Features
 * - XML file reading and writing (XMLManager::saveToFile(), LibXml2Document::loadFromFile()).
 * - Well-formedness checking while parsing. No DTD or schema validation is performed.
 * - Attributes, and element names as lexical QNames (a prefixed name such as a:b is kept as written).
 * - Slash-separated child lookup (LibXml2Element::getChild()).
 * - Deep copy of elements between documents (LibXml2Document::importChild()).
 *
 * @section xml_usage_sec Usage Example
 * @code
 * auto doc = TK4CPP::XML::LibXml2Document::create();
 * if (doc->loadFromFile(std::filesystem::path("data.xml"))) {
 *     auto root = doc->root();                 // nullptr if the document has no root
 *     if (root) {
 *         auto name = root->attribute("name"); // nullptr if the attribute is missing
 *         if (name) {
 *             std::string value = name->value();
 *         }
 *     }
 * }
 * @endcode
 *
 * @section xml_layers_sec Layers
 * The abstract interfaces are pure virtual. The libxml2 backend implements them. XMLManager is a set of
 * static templates that create, load and save any type satisfying isXmlDocument. Each LibXml2Element
 * holds a shared_ptr to a detail::DocState, which owns the libxml2 document and the detached nodes.
 *
 * @dot
 * digraph xml_layers {
 *   rankdir=BT;
 *   node [shape=box, fontsize=10];
 *   IXmlAttribute [label="IXmlAttribute\n(abstract)"];
 *   IXmlElement [label="IXmlElement\n(abstract)"];
 *   IXmlDocument [label="IXmlDocument\n(abstract)"];
 *   XMLManager [label="XMLManager\n(static factories, file I/O)", shape=component];
 *   LibXml2Attribute [label="LibXml2Attribute\n(name and value copies)"];
 *   LibXml2Element [label="LibXml2Element\n(wraps one _xmlNode*)"];
 *   LibXml2Document [label="LibXml2Document\n(parse, serialize)"];
 *   DocState [label="detail::DocState\n(xmlDoc and orphans)", shape=component];
 *   xmlDoc [label="libxml2 xmlDoc\n(external)", style=dashed];
 *   xmlNode [label="libxml2 _xmlNode\n(not owned by the wrapper)", style=dashed];
 *   LibXml2Attribute -> IXmlAttribute [label="implements", arrowhead=empty];
 *   LibXml2Element -> IXmlElement [label="implements", arrowhead=empty];
 *   LibXml2Document -> IXmlDocument [label="implements", arrowhead=empty];
 *   IXmlElement -> IXmlAttribute [label="attributes() returns"];
 *   IXmlDocument -> IXmlElement [label="root(), createElement(), importChild()"];
 *   XMLManager -> IXmlDocument [label="templates over T"];
 *   LibXml2Element -> DocState [label="shared_ptr: keeps document alive"];
 *   LibXml2Document -> DocState [label="shared_ptr: owns, replaced on parse"];
 *   DocState -> xmlDoc [label="owns, frees with xmlFreeDoc"];
 *   LibXml2Element -> xmlNode [label="raw m_node, non-owning", style=dashed];
 * }
 * @enddot
 *
 * @section xml_tree_sec Document tree, traversal and serialization
 * A document is a libxml2 tree. The element wrappers point into it, and nodes that are not linked into the
 * tree are kept as orphans, so that each one is freed exactly once when the document state is destroyed.
 * Children are visited in document order. children() and value() skip nodes that are not elements, text or
 * CDATA, so comments and processing instructions are not visible through the interface, but libxml2 keeps
 * them in the tree.
 *
 * @dot
 * digraph xml_tree {
 *   rankdir=TB;
 *   node [shape=box, fontsize=10];
 *   state [label="DocState\n(shared by document and wrappers)", shape=component];
 *   xdoc [label="xmlDoc\n(XML_DOCUMENT_NODE)"];
 *   root [label="<People>\n(root, XML_ELEMENT_NODE)"];
 *   person [label="<Person>\n(XML_ELEMENT_NODE)"];
 *   attr [label="name=\"Alice\"\n(properties list)", style=dashed];
 *   text [label="text node\n(XML_TEXT_NODE)", style=dashed];
 *   addr [label="<Address>\n(XML_ELEMENT_NODE)"];
 *   orphan [label="<lonely>\n(detached, parent == NULL)"];
 *   wrapper [label="LibXml2Element\n(shared_ptr<DocState>, _xmlNode*)", shape=note];
 *   state -> xdoc [label="doc: owned, xmlFreeDoc()"];
 *   xdoc -> root [label="children: document element"];
 *   root -> person [label="children: element nodes in order"];
 *   person -> attr [label="properties: attributes"];
 *   person -> text [label="children: text and CDATA"];
 *   person -> addr [label="children: element nodes"];
 *   state -> orphan [label="orphans: freed if still parentless"];
 *   wrapper -> person [label="m_node: non-owning", style=dashed];
 *   wrapper -> state [label="m_state: keeps alive"];
 * }
 * @enddot
 *
 * @par Parsing
 * LibXml2Document::loadFromFile() reads the whole file into memory and calls parse(), which uses
 * xmlCtxtReadMemory() with the options XML_PARSE_NONET, XML_PARSE_NOBLANKS, XML_PARSE_NOERROR and
 * XML_PARSE_NOWARNING. A successful parse replaces the document state; a failed parse leaves the document
 * unchanged and sets lastError().
 *
 * @par Traversal and lookup
 * children(), attributes() and parent() walk the libxml2 sibling and parent links. getChild() follows a
 * slash-separated path, taking the first matching child at each level (see the formula below).
 *
 * @par Insertion and detachment
 * createElement() and appendChild() create nodes; appendElement() moves an existing element and rejects
 * cycles; removeChild() detaches an element into the orphan set. importChild() deep-copies an element
 * into this document, so the result never shares nodes with the source.
 *
 * @par Serialization
 * saveToString() dumps the libxml2 document with indentation, using the encoding set by setEncoding() and
 * the standalone flag set by setStandalone(). XMLManager::saveToString() and saveToFile() call it.
 *
 * @par Ownership
 * - LibXml2Document owns a shared_ptr to its DocState. The DocState owns the xmlDoc (freed with xmlFreeDoc())
 *   and the orphan nodes (freed with xmlFreeNode() while they are still parentless).
 * - A LibXml2Element holds a shared_ptr to the DocState and a raw, non-owning pointer to its node. Elements keep
 *   the libxml2 document alive after the LibXml2Document object is destroyed or reloaded.
 * - LibXml2Attribute holds copies of its strings and no libxml2 reference.
 *
 * @section xml_algorithms_sec Algorithms and complexity
 * The step-by-step algorithms are given under @par Algorithm at each function: parse(), loadFromFile(),
 * getChild(), appendElement(), importChild(), saveToString() and the DocState destructor. The main relation
 * is the path lookup. With k path segments and c_i child nodes scanned at segment i:
 *
 * \f[ T_{\text{getChild}} = \sum_{i=1}^{k} c_i \f]
 *
 * Each comparison builds a std::string, so the constant factor is an allocation per child.
 *
 * @section xml_errors_sec Error behaviour
 * | Operation | Failure is reported as |
 * | :-- | :-- |
 * | LibXml2Document(rootName) | std::invalid_argument for an invalid non-empty name; std::bad_alloc |
 * | loadFromFile(), loadFromString() | false; document unchanged; lastError() gives the reason |
 * | createElement(), appendChild(), importChild() | nullptr for an invalid name (importChild: null source) |
 * | appendElement() | nullptr when the child is rejected |
 * | setName(), setAttribute() | silently ignored when the name is invalid |
 * | removeChild(), removeAttribute() | silently ignored when there is nothing to remove |
 * | getChild(), hasChild() | nullptr, false |
 * | XMLManager::saveToFile() | false: missing parent, Skip on an existing file, or write failure |
 * | XMLManager::loadFromFile(), loadFromString() | empty document; parse errors are not reported |
 *
 * @section xml_threading_sec Thread safety and security
 * Distinct documents may be used from different threads. A document and all elements obtained from it must not
 * be used concurrently without external synchronization. Parsing does not access the network (XML_PARSE_NONET)
 * and does not substitute entities or load the external DTD subset. The parser options do not explicitly forbid
 * opening local files named by external entities, and the test ExternalEntitiesAreNotResolved accepts either
 * outcome, so this is not verified.
 *
 * @section xml_limits_sec Known limitations
 * @warning Names and values are passed as C strings, so bytes after a NUL character are dropped.
 * @warning setName() on a prefixed element keeps the prefix, so the result is prefix:newname.
 * @warning The generic importChild() path does not check xmlSetProp() or xmlAddChild(), and nodes built before
 *          a std::bad_alloc are not freed.
 * @warning setEncoding() does not check the name; an unusable name may make saveToString() return an empty string.
 * @warning XMLManager::loadFromFile() and loadFromString() discard parse errors and return an empty document.
 * @note attributes() returns the properties list only. Namespace declarations (xmlns) are kept by libxml2 as
 *       namespace definitions and are not returned; this was not tested.
 * @todo Check whether appending the document root element with appendElement() leaves root() consistent.
 * @todo Verify the namespace reconciliation of importChild() for copied prefixed elements.
 *
 * @section xml_files_sec Files
 * All files in the xml folder and its subfolders are part of this group. The tests and the old/ folder
 * are not part of the installed module.
 *
 * @par References
 * - [libxml2 documentation](https://www.xmlsoft.org/)
 * - [Extensible Markup Language (XML) 1.0 (Fifth Edition)](https://www.w3.org/TR/xml/)
 *
 * @{ ***************************************************************************/
