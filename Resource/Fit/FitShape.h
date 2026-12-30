#pragma once
#include "../RZHierarchy.h"
#include "../RZModelScene.h"
#include "FitModel.h"

namespace pkzlib::fit
{
void FitShape(Model& model, const RZHierarchy& skeleton, const RZModelScene& original);
} // namespace pkzlib::fit
