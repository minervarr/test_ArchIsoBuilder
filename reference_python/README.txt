reference_python: the original Python core of ArchIsoBuilder (package archiso_creation), moved here
unchanged from src_ArchIsoBuilder/src/archiso_creation. It is the ORACLE of the conformance tests
(conformance/conformance.py): it defines the correct behaviour of the C++ core in src_ArchIsoBuilder.
The developer front ends in ../tools still drive this core.

It is not modified. The one thing a host has to do is point render.ASSETS at the assets folder of
src_ArchIsoBuilder (the module computes it relative to its own file, which no longer sits next to it);
tools/archiso_frontends/__init__.py and conformance/conformance.py do that after the import.
Python 3.11+, no third-party dependency.
