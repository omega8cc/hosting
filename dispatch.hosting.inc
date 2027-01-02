<?php

/**
 * @file
 * Drush include for the Hosting module's dispatch command.
 */

/**
 * Main queue processing drush command for hostmaster.
 *
 * This is a single command, which will (based on configuration) run all the
 * other queue commands (cron, backup, tasks, stats). This is done so that there
 * is only one cron job to configure, and allow the frequency of calls to be
 * configured from the frontend interface.
 */
function drush_hosting_dispatch() {
  $now = REQUEST_TIME;
  hosting_queue_set_last_run('dispatch', $now);
  drush_log(dt("Dispatching queues."));
  hosting_account_is_held_copy_note();
  $platform = node_load(HOSTING_OWN_PLATFORM);
  $root = $platform->publish_path;

  if (variable_get('hosting_dispatch_enabled', FALSE)) {
    $queues = hosting_get_queues();
    foreach ($queues as $queue => $info) {
      $semaphore = "hosting_dispatch_{$queue}_running";
      $lock_wait = drush_get_option('lock-wait', HOSTING_QUEUE_DEFAULT_LOCK_WAIT);
      if (!lock_wait($semaphore, $lock_wait) || drush_get_option('force', FALSE)) {
        if (lock_acquire($semaphore, HOSTING_QUEUE_LOCK_TIMEOUT)) {
          drush_log(dt('Acquired lock on @queue queue.', array('@queue' => $queue)));
        }
        elseif (drush_get_option('force', FALSE)) {
          drush_log(dt('Bypassing lock on @queue queue.', array('@queue' => $queue)), 'warning');
        }
        else {
          drush_die(dt('Cannot acquire lock on @queue queue.', array('@queue' => $queue)));
        }
      }
      else {
        drush_die(dt("Cannot acquire lock on @queue queue after waiting @wait seconds. A longer wait time can be set with the --lock-wait option.", array('@queue' => $queue, '@wait' => $lock_wait)));
      }

      if ($info['enabled']) {
        if (!isset($info['running_items'])) {
          $info['running_items'] = 0;
        }
        // Re-read last_run while we hold the dispatch semaphore. $info["last"] was
        // snapshotted by hosting_get_queues() BEFORE this lock, and the forked
        // hosting-<queue> only stamps last_run seconds later, so two dispatch runs
        // racing here both saw the stale timestamp, both passed the frequency gate,
        // and each forked a full batch -- up to 2x the configured limit. The
        // re-read plus the synchronous stamp below make this semaphore actually
        // serialize: a run behind it sees the fresh timestamp and is gated out.
        // The stamp lives in the hosting_queue_run table and is read from it on
        // every call, so a sibling's write is seen here without reloading the
        // variable table.
        // For the tasks queue, first reap PROCESSING rows whose runner
        // process is gone: a runner that dies without its shutdown handler
        // (signal kill, code-tree swap during a hostmaster upgrade, host
        // reboot) never writes a final status, and each such orphan is
        // subtracted from the concurrency budget below for the whole
        // running-items window - with the default single-task limit the
        // queue wedges for eight hours per orphan. Then re-count under the
        // semaphore: the pre-lock snapshot from hosting_get_queues() misses
        // both a sibling's just-forked batch and anything the reap healed.
        if ($queue == 'tasks' && function_exists('hosting_task_reap_orphaned_tasks')) {
          $reaped = hosting_task_reap_orphaned_tasks();
          if ($reaped) {
            drush_log(dt('Reaped @count orphaned task(s) left in processing by dead runners.', array('@count' => $reaped)), 'warning');
          }
          $info['running_items'] = hosting_task_count_running();
        }
        $last = hosting_queue_last_run($queue);
        if ($last === FALSE) {
          $last = $info["last"];
        }
        if (($now - $last) >= $info["calc_frequency"] || drush_get_option('force', FALSE)) {
          $count = $info['calc_items'] - $info['running_items'];
          if ($queue == 'tasks' && !drush_get_option('force', FALSE) && function_exists('hosting_task_count') && !hosting_task_count()) {
            // Nothing queued, counted under the semaphore: a runner would
            // bootstrap the panel a second time only to find no task, every
            // minute on every panel. Not stamped, so a task queued before the
            // next dispatch starts at that dispatch.
            drush_log(dt("No task queued; not starting a runner."));
          }
          elseif ($queue == 'cron' && !drush_get_option('force', FALSE) && function_exists('hosting_cron_site_due') && !hosting_cron_site_due()) {
            // The same for the cron queue when no site's cron is due: the
            // runner would find no site and end. Not stamped, so a site that
            // comes due starts at the next dispatch.
            drush_log(dt("No site's cron is due; not starting a runner."));
          }
          elseif ($count <= 0) {
            drush_log(dt("Maximum number of tasks (@count) already running.", array('@count' => $info['running_items'])));
          }
          elseif (!drush_get_option('force', FALSE) && !lock_may_be_available("hosting_queue_{$queue}_running")) {
            // The previous runner of this queue still holds its lock (a site
            // cron can take minutes): a new one would wait for the lock and
            // then die. Not stamped, so the next dispatch starts it once the
            // lock is free.
            drush_log(dt("The @queue queue is still being processed; not starting another runner.", array('@queue' => $queue)));
          }
          else {
            // Stamp the run now, before forking, so a dispatch serialized behind
            // this semaphore is gated out instead of launching a second batch.
            hosting_queue_set_last_run($queue, $now);
            drush_log(dt("Found @running running tasks, starting @count out of @max items.",
                    array(
                      '@running' => $info['running_items'],
                      '@count' => $count,
                      '@max' => $info['calc_items'])
                      )
                    );
            drush_invoke_process('@self', "hosting-" . $queue, array(), array('items' => $count, 'strict' => FALSE), array('fork' => TRUE));
          }
        }
        else {
          drush_log(dt("Too early for queue @queue.", array('@queue' => $queue)));
        }
      }
      else {
        drush_log(dt("Queue @queue disabled.", array('@queue' => $queue)));
      }

      drush_log(dt('Releasing @queue lock.', array('@queue' => $queue)));
      lock_release($semaphore);
    }
  }
  else {
    drush_log(dt("Dispatching disabled."));
  }
}
