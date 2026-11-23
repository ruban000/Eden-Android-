# disable PCH for module targets

# TODO: better solution
macro(ModulePCH target)
    set_target_properties(${target} PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
endmacro()