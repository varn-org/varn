#include "varn/xml/XmlDocument.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

namespace varn::xml
{

// A list of attributes can name one twice, which no XML parser reads back, so the document refuses it.
TEST(XmlDocument, WriteRefusesAnAttributeThatAppearsTwice)
{
    XmlDocument::Node node;
    node.name = "item";
    node.attributes = {{"id", "1"}, {"id", "2"}};

    try
    {
        XmlDocument::write(node);
        FAIL() << "The attribute appears twice.";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_STREQ(error.what(), "The attribute \"id\" of the element \"item\" appears more than once.");
    }
}

} // namespace varn::xml
