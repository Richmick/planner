#pragma once

#include <drogon/utils/coroutine.h>

namespace coro
{
	template< class R = void >
	using task = drogon::Task< R >;
	/// Coroutine that automatically is planned on event loop during construction
	using detached_task = drogon::AsyncTask;
	/// Mutex optimized for event loop and coroutines
	using mutex = drogon::Mutex;
	inline auto sleep(trantor::EventLoop* wake_loop, std::chrono::duration< double > dur)
	{ return drogon::sleepCoro(wake_loop, dur);}

	struct commit_awaiter;
	inline commit_awaiter commit(std::shared_ptr< drogon::orm::Transaction >&& transaction);
}

struct coro::commit_awaiter: public drogon::CallbackAwaiter< bool >
{
	std::shared_ptr< drogon::orm::Transaction > transaction_;

	void await_suspend(std::coroutine_handle<> handle)
	{
		// Drogon submits COMMIT when the last transaction reference is released.
		std::shared_ptr transaction = std::move(transaction_);
		transaction->setCommitCallback([this, handle](bool committed)
					{
						setValue(committed);
						handle.resume();
					});
	}
	void await_resume()
	{
		if (!drogon::CallbackAwaiter< bool >::await_resume())
		{
			throw std::runtime_error("Database commit failed");
		}
	}
};
inline coro::commit_awaiter coro::commit(std::shared_ptr< drogon::orm::Transaction >&& transaction)
{
	return {{}, std::move(transaction)};
}
