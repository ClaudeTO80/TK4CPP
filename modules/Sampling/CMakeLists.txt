
set(_sources
    src/Sobol.cpp
)

tk4cpp_add_module(
    NAME            Sampling
    DESCRIPTION     "TK4CPP quasi-random sampling: Sobol low-discrepancy sequence in up to 11 dimensions"
    SOURCES         ${_sources}
)
