#pragma once
#include "../RZHierarchy.h"
#include "FitModel.h"

namespace pkzlib::fit
{
bool FitRig(Model& model, const RZHierarchy& skeleton);
} // namespace pkzlib::fit
