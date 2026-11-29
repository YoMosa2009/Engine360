// The lightweight Xbox D3D bridge borrows engine-owned resource bindings.
// Clear those pointers before destruction; a full-screen draw consumes no IB.
// Shared with the CPU regression so stale-pointer behavior is testable without a GPU.
#pragma once
#include <cstdint>
namespace fnx {
template<class T> inline void forgetBorrowedBinding(T*& binding,const T* retiring){
    if(binding==retiring)binding=nullptr;
}
template<class T> inline void markIndexUse(bool indexed,T* index,uint32_t epoch){
    if(!indexed || !index)return;
    if(index->mem)index->mem->serial=epoch;
}
}
