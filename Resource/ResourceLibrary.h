#pragma once

#include <vector>

#include "../Package/PKPackage.h"

template <class T>
std::vector<T> ParseLibraries(const PKPackage& package, uint32_t type)
{
    std::vector<T> resources;
    for (const CMChunk& root : package.rootChunks)
        if (root.GetMaskedID() == Root)
            for (const CMChunk* library : root.FindChildren(type))
                for (const CMChunk* resource : library->FindChildren(GenSub_Resource))
                    resources.push_back(T::Parse(*resource));
    return resources;
}
