#pragma once
#include "ZTypes.h"
#include <string>
#include <list>
#include <map>
#include <set>
#include <mutex>
#include <assert.h>
#include <iostream>
#include <sstream>
#include <atomic>
#include <vector>


class IMessageTarget
{
public:
    virtual std::string GetTargetName() = 0;                                // a unique identifier
    virtual bool        ReceiveMessage(const class ZMessage& message) = 0;  // true if the message was handled

    // Whether ReceiveMessage only puts the message by for another thread. Such a target is handed its
    // messages under the message system's lock, so it can be unregistered and freed on any thread. One
    // that acts on them there and then is called without the lock, and has to outlive the message loop.
    virtual bool        OnlyQueuesMessages() const { return false; }
};

// Format:
// {
// [type=]type  (required)
// target = target  (optional)
// key1 = value1    (optional)
// ...
// keyn = valuen    (optional)
// }
//
// As a packed string:
// type=type;key1=val1...keyn=valn
class ZMessage
{
    friend class ZMessageSystem;
public:
    ZMessage();

    ZMessage(std::string sRaw)
    {
        FromString(sRaw);
    };

    ZMessage(const ZMessage& rhs);

    ~ZMessage();




    // Fallback converter, slower than the overloads below.
    template <typename T>
    std::string ConvertToString(const T& val) 
    {
        std::stringstream ss;
        ss << val;
        return ss.str();
    }
  
    std::string ConvertToString(const int64_t& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const uint64_t& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const int32_t& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const uint32_t& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const float& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const double& val) {
        return std::to_string(val);
    }
    std::string ConvertToString(const std::string& val) {
        return val;
    }
    std::string ConvertToString(const char* const& val) {
        return std::string(val);
    }

    



    template <typename T, typename...Types>
    ZMessage(const std::string& type, const std::string& key, T val, Types...more)
    {
        mType = type;
        ToMessage(key, val, more...);
    }

    ZMessage(const std::string& type, class IMessageTarget* pTarget)
    {
        mType = type;
        assert(pTarget);
        SetTarget(pTarget->GetTargetName());
    }


    template <typename T, typename...Types>
    ZMessage(const std::string& type, class IMessageTarget* pTarget, std::string key, T val, Types...more)
    {
        mType = type;
        assert(pTarget);
        SetTarget(pTarget->GetTargetName());
        ToMessage(key, val, more...);
    }

    template <typename S, typename...SMore>
    inline void ToMessage(const std::string& key, S val, SMore...moreargs)
    {
        mKeyValueMap[key] = ConvertToString(val);
        return ToMessage(moreargs...);
    }

    inline void ToMessage() {}   // needed for the variadic with no args

    std::string     GetTarget() const 
    { 
        tKeyValueMap::const_iterator it = mKeyValueMap.find("target");
        if (it == mKeyValueMap.end())
            return "";

        return (*it).second; 
    }
    void            SetTarget(const std::string& sTarget) { mKeyValueMap["target"] = sTarget; }

    std::string     GetType() const { return mType; }
    void            SetType(const std::string& sType) { mType = sType; }

    bool            HasParam(const std::string& sKey) const;
    std::string     GetParam(const std::string& sKey) const;
    void            SetParam(const std::string& sKey, const std::string& sVal);

    void            FromString(const std::string& sMessage);
    std::string     ToString() const;

    operator std::string() const { return ToString(); }

private:
    tKeyValueMap    mKeyValueMap;
    std::string     mType;
};




typedef std::list<ZMessage>                         tMessageList;
typedef std::set<IMessageTarget*>                   tMessageTargetSet;
typedef std::map<std::string, tMessageTargetSet>    tMessageToMessageTargetsMap;
typedef std::map<std::string, IMessageTarget*>      tNameToMessageTargetMap;


class ZMessageSystem
{
public:
    ZMessageSystem();
    ~ZMessageSystem();

    void    Process();

    void    RegisterTarget(IMessageTarget* pTarget);
    void    UnregisterTarget(IMessageTarget* pTarget);
    bool    IsRegistered(const std::string& sTargetName);

    void    AddNotification(const std::string& sMessageType, IMessageTarget* pTarget);
    void    RemoveNotification(const std::string& sMessageType, IMessageTarget* pTarget);
    void    RemoveAllNotifications(IMessageTarget* pTarget);

    void    Post(const std::string& sRawMessage);
    void    Post(const ZMessage& message);

    std::string                 GenerateUniqueTargetName();

private:

    tMessageList                mMessageQueue;
    std::mutex                  mMessageQueueMutex;

    // Windows come and go on their own threads while the main one hands messages out. See
    // IMessageTarget::OnlyQueuesMessages.
    std::recursive_mutex        mTargetsMutex;
    tMessageToMessageTargetsMap mMessageToMessageTargetsMap;
    tNameToMessageTargetMap     mNameToMessageTargetMap;

    bool                        mbProccessing;
    std::atomic<int64_t>        mnUniqueTargetNameCount;
};

extern ZMessageSystem           gMessageSystem;
