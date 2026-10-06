#include "varn/xml/XmlDocument.h"

#include <stdexcept>

namespace varn::xml
{

bool XmlDocument::available()
{
    return false;
}

XmlDocument::Node XmlDocument::parse(std::string_view /*text*/)
{
    throw std::runtime_error("The XML module is not available in this build.");
}

std::string XmlDocument::write(const Node& /*root*/, int /*indent*/)
{
    throw std::runtime_error("The XML module is not available in this build.");
}

} // namespace varn::xml
