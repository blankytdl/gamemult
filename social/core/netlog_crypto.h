#pragma once
#include "netlog.h"
namespace gl { class Identity; }
namespace gl::social::core { NetSigner SignerFor( const gl::Identity &id ); }   // the identity must outlive the signer
