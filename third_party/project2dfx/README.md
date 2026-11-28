# Project2DFX distant traffic headers

`DistantTraffic.hpp`, `DistantMesh.hpp`, `DistantCarMesh.hpp` and `DistantBoatMesh.hpp` are copied unchanged from
`source/` of https://github.com/ThirteenAG/III.VC.SA.IV.Project2DFX at commit
`16509fcac44f0d0ea9eccc25d047055877c020b8` (GPL-3.0). They hold the game-independent traffic simulation and the
generated low-detail car and boat meshes. `host/src/native/project2dfx_traffic.cpp` supplies the `CVector` type
they use and the San Andreas glue (the path graph, density, signals, rendering), which the SA plugin's
`DistantCars.ixx` and `DistantCarRenderer.ixx` do upstream.
